#ifndef ACTION_TIMELINE_H
#define ACTION_TIMELINE_H

#include <QAbstractScrollArea>
#include <functional>

#include "replay_timeline.h"

class ActionTimeline : public QAbstractScrollArea {
  Q_OBJECT

 public:
  struct Activation {
    int row;
    int node;
  };
  ActionTimeline(const Replay::Log& log, const Replay::Timeline& timeline,
                 QWidget* parent);
  void setFilter(const std::function<bool(const Replay::Node&)>& matches,
                 qint64 from, qint64 through);
  std::optional<Activation> adjacent(bool forward) const;
  int runningNode() const;

 signals:
  void activated(int row, int node);

 protected:
  void paintEvent(QPaintEvent*) override;
  void mousePressEvent(QMouseEvent* event) override;

 private:
  int rowHeight() const;
  int timeX(qint64 usec) const;
  struct Lane {
    int node;
    std::vector<Replay::ActionRun> runs;
  };
  const Replay::Log& _log;
  const Replay::Timeline& _timeline;
  std::vector<Lane> _lanes;
  std::vector<Activation> _starts;
};

#endif
