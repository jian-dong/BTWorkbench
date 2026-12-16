#include "action_timeline.h"

#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>
#include <algorithm>

ActionTimeline::ActionTimeline(const Replay::Log& log,
                               const Replay::Timeline& timeline,
                               QWidget* parent)
    : QAbstractScrollArea(parent), _log(log), _timeline(timeline) {
  setObjectName("actionTimeline");
  setToolTip(tr("Action RUNNING intervals. Click a bar to jump to its start."));
  setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  setFrameShape(QFrame::NoFrame);
  viewport()->setCursor(Qt::PointingHandCursor);
}

int ActionTimeline::rowHeight() const { return fontMetrics().height() + 6; }

void ActionTimeline::setFilter(
    const std::function<bool(const Replay::Node&)>& matches, qint64 from,
    qint64 through) {
  _lanes.clear();
  _starts.clear();
  for (int i = 0; i < static_cast<int>(_log.nodes.size()); ++i) {
    const auto& node = _log.nodes[i];
    if (node.type != NodeType::ACTION || !matches(node)) {
      continue;
    }
    auto runs = Replay::actionRuns(_log, node);
    if (runs.empty()) {
      continue;
    }
    for (const auto& run : runs) {
      if (run.from >= from && run.from <= through) {
        _starts.push_back({run.row, i});
      }
    }
    _lanes.push_back({i, std::move(runs)});
  }
  std::sort(_starts.begin(), _starts.end(),
            [](Activation a, Activation b) { return a.row < b.row; });
  const int count = static_cast<int>(_lanes.size());
  const int visible = std::min(count, 5);
  setFixedHeight(visible * rowHeight());
  verticalScrollBar()->setRange(0, count - visible);
  verticalScrollBar()->setPageStep(visible);
  setVisible(count > 0);
  viewport()->update();
}

std::optional<ActionTimeline::Activation> ActionTimeline::adjacent(
    bool forward) const {
  const int row = _timeline.row();
  auto it = std::lower_bound(_starts.begin(), _starts.end(), row + int(forward),
                             [](Activation a, int r) { return a.row < r; });
  if (forward && it != _starts.end()) {
    return *it;
  }
  if (!forward && it != _starts.begin()) {
    return *std::prev(it);
  }
  return std::nullopt;
}

int ActionTimeline::runningNode() const {
  int node = -1;
  int latest = -2;
  for (const auto& lane : _lanes) {
    const auto end = std::upper_bound(
        lane.runs.begin(), lane.runs.end(), _timeline.row(),
        [](int row, const Replay::ActionRun& run) { return row < run.row; });
    if (end != lane.runs.begin()) {
      const auto& run = *std::prev(end);
      if (run.row > latest && _timeline.row() < run.endRow) {
        latest = run.row;
        node = lane.node;
      }
    }
  }
  return node;
}

int ActionTimeline::timeX(qint64 usec) const {
  const auto& window = _timeline.window();
  const int right = viewport()->width() - 1;
  const int left = viewport()->width() / 3;
  const double width =
      std::max<qint64>(1, window.throughUsec - window.fromUsec);
  const auto time = std::clamp(usec, window.fromUsec, window.throughUsec);
  return left + qRound((right - left) * ((time - window.fromUsec) / width));
}

void ActionTimeline::paintEvent(QPaintEvent*) {
  QPainter painter(viewport());
  const auto& window = _timeline.window();
  const int left = timeX(window.fromUsec);
  const int first = verticalScrollBar()->value();
  for (int i = first; i < static_cast<int>(_lanes.size()); ++i) {
    const int y = (i - first) * rowHeight();
    if (y >= viewport()->height()) {
      break;
    }
    const auto& lane = _lanes[i];
    const auto& node = _log.nodes[lane.node];
    painter.fillRect(0, y, viewport()->width(), rowHeight(),
                     i % 2 ? palette().alternateBase() : palette().base());
    painter.setPen(palette().text().color());
    painter.drawText(
        3, y, left - 6, rowHeight(), Qt::AlignVCenter,
        fontMetrics().elidedText(node.instanceName, Qt::ElideRight, left - 6));
    auto it = std::lower_bound(
        lane.runs.begin(), lane.runs.end(), window.fromUsec,
        [](const auto& run, qint64 t) { return run.through < t; });
    for (; it != lane.runs.end() && it->from <= window.throughUsec; ++it) {
      const int x = timeX(it->from);
      const bool current =
          it->row <= _timeline.row() && _timeline.row() < it->endRow;
      painter.fillRect(x, y + 4, std::max(1, timeX(it->through) - x),
                       rowHeight() - 8,
                       current ? QColor("#e69b35") : QColor("#5899b6"));
    }
  }
  const int cursor = timeX(_timeline.positionUsec());
  painter.setPen(palette().text().color());
  painter.drawLine(cursor, 0, cursor, viewport()->height());
}

void ActionTimeline::mousePressEvent(QMouseEvent* event) {
  const int lane =
      verticalScrollBar()->value() + event->pos().y() / rowHeight();
  if (event->button() != Qt::LeftButton || _timeline.playing() || lane < 0 ||
      lane >= static_cast<int>(_lanes.size())) {
    return;
  }
  const auto& window = _timeline.window();
  const auto& item = _lanes[lane];
  const int x = event->pos().x();
  for (const auto& run : item.runs) {
    if (run.through >= window.fromUsec && run.from <= window.throughUsec &&
        x >= timeX(run.from) && x <= timeX(run.through)) {
      emit activated(run.row, item.node);
      return;
    }
  }
}
