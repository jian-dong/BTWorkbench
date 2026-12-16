#include "replay_log.h"

#include <sqlite3.h>

#include <QIODevice>
#include <QJsonDocument>
#include <QJsonObject>
#include <algorithm>
#include <limits>
#include <memory>
#include <stdexcept>

#include "btlog_codec.h"

namespace Replay {
qint64 Log::durationUsec() const {
  const qint64 last = transitions.empty() ? 0 : transitions.back().timeUsec;
  return std::max(last, recordedDurationUsec.value_or(0));
}

// Apply the most recent /clock sample. Holding the last value preserves
// pauses and never moves an event across a future simulation step.
bool Log::loadSimulationClock(QIODevice& samples) {
  if (!recordedDurationUsec || alternate || epochUsec <= 0 ||
      samples.readLine(80) !=
          "bt-workbench-clock-v1," + QByteArray::number(epochUsec) + '\n') {
    return false;
  }
  constexpr qint64 maxEndpointGapUsec = 100000;
  AlternateClock clock{};
  clock.times.reserve(transitions.size());
  qint64 lastWall = -1;
  qint64 lastSim = -1;
  qint64 startSim = -1;
  while (!samples.atEnd()) {
    const auto fields = samples.readLine(64).trimmed().split(',');
    if (fields.size() != 2) {
      return false;
    }
    bool wallOk = false, simOk = false;
    const auto wall = fields[0].toLongLong(&wallOk);
    const auto sim = fields[1].toLongLong(&simOk);
    if (!wallOk || !simOk || wall <= lastWall || sim < 0 || sim < lastSim) {
      return false;
    }
    const auto elapsed = wall - epochUsec;
    if (elapsed <= 0 && elapsed >= -maxEndpointGapUsec) {
      startSim = sim;
    } else if (startSim < 0 || sim - startSim > BtLog::MaxTimeUsec) {
      return false;
    }
    while (clock.times.size() < transitions.size() &&
           transitions[clock.times.size()].timeUsec < elapsed) {
      clock.times.push_back(lastSim - startSim);
    }
    if (elapsed <= durationUsec()) {
      clock.durationUsec = sim - startSim;
    }
    lastWall = wall;
    lastSim = sim;
  }
  // Reject incomplete captures, stale sidecars and clock resets. The original
  // wall-time recording remains independently usable.
  if (startSim < 0 ||
      lastWall - epochUsec < durationUsec() - maxEndpointGapUsec) {
    return false;
  }
  clock.times.resize(transitions.size(), clock.durationUsec);
  alternate = std::move(clock);
  return true;
}

void Log::switchClock() {
  if (!alternate) {
    return;
  }
  for (size_t i = 0; i < transitions.size(); ++i) {
    std::swap(transitions[i].timeUsec, alternate->times[i]);
  }
  std::swap(*recordedDurationUsec, alternate->durationUsec);
  simulationTime = !simulationTime;
}

qint64 Log::wallTimeUsec(int row) const {
  return simulationTime ? alternate->times.at(row)
                        : transitions.at(row).timeUsec;
}

bool writeQueryJson(QIODevice& output, const Log& log,
                    const std::vector<int>& rows) {
  QJsonObject header{
      {QStringLiteral("schema"),
       QStringLiteral("bt-workbench.transition-query/1")},
      {QStringLiteral("recording_epoch_usec"),
       log.epochUsec == 0 ? QJsonValue() : QJsonValue(log.epochUsec)},
      {QStringLiteral("transition_count"), static_cast<qint64>(rows.size())},
  };
  if (log.recordedDurationUsec) {
    QJsonObject initial;
    QJsonObject final;
    for (const auto& node : log.nodes) {
      const auto key = QString::number(node.uid);
      const auto last =
          node.transitionRows.empty()
              ? node.initialStatus
              : log.transitions[node.transitionRows.back()].status;
      initial.insert(key,
                     QString::fromStdString(BT::toStr(node.initialStatus)));
      final.insert(key, QString::fromStdString(BT::toStr(last)));
    }
    header.insert("recording_duration_usec", log.durationUsec());
    header.insert("time_basis", log.simulationTime ? "simulation" : "wall");
    header.insert("initial_states", initial);
    header.insert("final_states", final);
  }
  auto buffer = QJsonDocument(header).toJson(QJsonDocument::Compact);
  buffer.chop(1);
  buffer += ",\"transitions\":[";
  bool first = true;
  for (const int row : rows) {
    const auto& transition = log.transitions.at(row);
    const auto& node = log.nodes.at(transition.node);
    QJsonObject entry{
        {QStringLiteral("log_row"), row},
        {QStringLiteral("time_usec"), transition.timeUsec},
        {QStringLiteral("tree_instance"), log.subtrees.at(node.subtree).name},
        {QStringLiteral("node_name"), node.instanceName},
        {QStringLiteral("registration_id"), node.registrationId},
        {QStringLiteral("uid"), node.uid},
        {QStringLiteral("previous"),
         QString::fromStdString(BT::toStr(transition.previous))},
        {QStringLiteral("status"),
         QString::fromStdString(BT::toStr(transition.status))},
    };
    if (log.alternate) {
      entry.insert("wall_time_usec", log.wallTimeUsec(row));
      entry.insert("simulation_time_usec", log.simulationTime
                                               ? transition.timeUsec
                                               : log.alternate->times.at(row));
    }
    const auto annotation = log.annotations.find(row);
    if (annotation != log.annotations.end()) {
      entry.insert(QStringLiteral("annotation"), annotation->second);
    }
    buffer += first ? "\n" : ",\n";
    first = false;
    buffer += QJsonDocument(entry).toJson(QJsonDocument::Compact);
    if (buffer.size() >= 128 * 1024) {
      if (output.write(buffer) != buffer.size()) {
        return false;
      }
      buffer.clear();
    }
  }
  buffer += "\n]}\n";
  return output.write(buffer) == buffer.size();
}

namespace {

std::unordered_map<int, int> adoptTree(Log& log, RuntimeTree tree) {
  log.subtrees = std::move(tree.subtrees);
  std::map<QString, int> offsets;
  for (int subtree = 0; subtree < static_cast<int>(log.subtrees.size());
       ++subtree) {
    const auto& instance = log.subtrees[subtree];
    offsets.emplace(instance.name, static_cast<int>(log.nodes.size()));
    for (int index = 1; index < static_cast<int>(instance.tree.nodesCount());
         ++index) {
      const auto* node = instance.tree.node(index);
      log.nodes.push_back({subtree,
                           index,
                           0,
                           node->instance_name,
                           node->model.registration_ID,
                           node->status,
                           {},
                           node->model.type});
    }
  }
  std::unordered_map<int, int> nodeByUid;
  for (const auto& [uid, location] : tree.nodes_by_uid) {
    const int node = offsets.at(location.tree) + location.index - 1;
    log.nodes.at(node).uid = uid;
    nodeByUid.emplace(uid, node);
  }
  return nodeByUid;
}

void indexTransitions(Log& log) {
  for (int row = 0; row < static_cast<int>(log.transitions.size()); ++row) {
    auto& transition = log.transitions[row];
    auto& node = log.nodes[transition.node];
    transition.previous =
        node.transitionRows.empty()
            ? node.initialStatus
            : log.transitions[node.transitionRows.back()].status;
    node.transitionRows.push_back(row);
  }
}

using Database = std::unique_ptr<sqlite3, decltype(&sqlite3_close)>;
using Statement = std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)>;

[[noreturn]] void databaseError(sqlite3* database) {
  throw std::runtime_error(std::string("Execution log database: ") +
                           sqlite3_errmsg(database));
}

Database openDatabase(const QString& path) {
  sqlite3* handle = nullptr;
  const int result = sqlite3_open_v2(path.toUtf8().constData(), &handle,
                                     SQLITE_OPEN_READONLY, nullptr);
  Database database(handle, &sqlite3_close);
  if (!database) {
    throw std::runtime_error(
        "Could not allocate a connection to the execution log database");
  }
  if (result != SQLITE_OK) {
    databaseError(database.get());
  }
  sqlite3_busy_timeout(database.get(), 250);
  return database;
}

Statement prepare(const Database& database, const char* sql) {
  sqlite3_stmt* statement = nullptr;
  if (sqlite3_prepare_v2(database.get(), sql, -1, &statement, nullptr) !=
      SQLITE_OK) {
    databaseError(database.get());
  }
  return Statement(statement, &sqlite3_finalize);
}

bool next(const Statement& statement) {
  const auto result = sqlite3_step(statement.get());
  if (result != SQLITE_ROW && result != SQLITE_DONE) {
    databaseError(sqlite3_db_handle(statement.get()));
  }
  return result == SQLITE_ROW;
}

QByteArray columnText(const Statement& statement, int column) {
  const auto* data = reinterpret_cast<const char*>(
      sqlite3_column_text(statement.get(), column));
  return QByteArray(data, sqlite3_column_bytes(statement.get(), column));
}

void bindSession(const Statement& statement, qint64 session) {
  if (sqlite3_bind_int64(statement.get(), 1, session) != SQLITE_OK) {
    databaseError(sqlite3_db_handle(statement.get()));
  }
}

}  // namespace

Log read(const QByteArray& content) {
  const auto header = BtLog::readHeader(content);
  Log log;
  log.epochUsec = header.epochUsec;
  const auto nodesByUid =
      adoptTree(log, parseRuntimeTree(QByteArray::fromRawData(
                         header.treeXml.data(), header.treeXml.size())));
  if (header.recording) {
    log.recordedDurationUsec = header.recording->durationUsec;
    for (const auto& [uid, status] : header.recording->initial) {
      const auto node = nodesByUid.find(uid);
      if (node == nodesByUid.end()) {
        throw std::runtime_error("Unknown node UID in recording initial state");
      }
      log.nodes[node->second].initialStatus = status;
    }
  }
  const BtLog::Transitions transitions(header.records);
  if (transitions.size() > std::numeric_limits<int>::max()) {
    throw std::runtime_error(
        "The log contains too many transitions for the replay timeline");
  }
  log.transitions.reserve(static_cast<size_t>(transitions.size()));
  transitions.visit(
      [&](quint16 uid) { return nodesByUid.count(uid) != 0; },
      [&](BtLog::Transition record) {
        log.transitions.push_back({record.timeUsec, nodesByUid.at(record.uid),
                                   NodeStatus::IDLE, record.status});
      });

  const auto byTime = [](const Transition& a, const Transition& b) {
    return a.timeUsec < b.timeUsec;
  };
  if (!std::is_sorted(log.transitions.cbegin(), log.transitions.cend(),
                      byTime)) {
    std::stable_sort(log.transitions.begin(), log.transitions.end(), byTime);
  }
  indexTransitions(log);
  return log;
}

std::vector<DatabaseSession> databaseSessions(const QString& path) {
  const auto database = openDatabase(path);
  const auto sessions = prepare(
      database,
      "SELECT session_id, date FROM Definitions ORDER BY session_id DESC");
  std::vector<DatabaseSession> result;
  while (next(sessions)) {
    const auto id = sqlite3_column_int64(sessions.get(), 0);
    result.push_back({id, QString::fromUtf8(columnText(sessions, 1))});
  }
  if (result.empty()) {
    throw std::runtime_error(
        "The execution log database contains no recording sessions");
  }
  return result;
}

Log readDatabase(const QString& path, qint64 sessionId) {
  const auto database = openDatabase(path);
  if (sqlite3_exec(database.get(), "BEGIN", nullptr, nullptr, nullptr) !=
      SQLITE_OK) {
    databaseError(database.get());
  }
  const auto definition = prepare(
      database, "SELECT xml_tree FROM Definitions WHERE session_id = ?1");
  bindSession(definition, sessionId);
  if (!next(definition)) {
    throw std::runtime_error(
        "The selected recording session could not be found");
  }

  Log log;
  const auto nodesByUid =
      adoptTree(log, parseRuntimeTree(columnText(definition, 0)));
  const auto transitions =
      prepare(database,
              "SELECT timestamp, node_uid, state, extra_data "
              "FROM Transitions WHERE session_id = ?1 ORDER BY timestamp");
  bindSession(transitions, sessionId);
  while (next(transitions)) {
    if (log.transitions.size() ==
        static_cast<size_t>(std::numeric_limits<int>::max())) {
      throw std::runtime_error(
          "The log contains too many transitions for the replay timeline");
    }
    if (sqlite3_column_type(transitions.get(), 0) != SQLITE_INTEGER ||
        sqlite3_column_type(transitions.get(), 1) != SQLITE_INTEGER ||
        sqlite3_column_type(transitions.get(), 2) != SQLITE_INTEGER) {
      throw std::runtime_error(
          "The database contains an incomplete transition");
    }
    const auto time = sqlite3_column_int64(transitions.get(), 0);
    const auto uid = sqlite3_column_int64(transitions.get(), 1);
    const auto status = sqlite3_column_int64(transitions.get(), 2);
    if (time < 0 || uid < 0 || uid > std::numeric_limits<quint16>::max() ||
        status < 0 || status > static_cast<int>(NodeStatus::SKIPPED)) {
      throw std::runtime_error("The database contains an invalid transition");
    }
    const auto node = nodesByUid.find(static_cast<int>(uid));
    if (node == nodesByUid.end()) {
      throw std::runtime_error("A transition refers to an unknown node ID");
    }
    if (log.transitions.empty()) {
      log.epochUsec = time;
    }
    const auto text = columnText(transitions, 3);
    if (!text.isEmpty()) {
      log.annotations.emplace(static_cast<int>(log.transitions.size()),
                              QString::fromUtf8(text));
    }
    log.transitions.push_back({time - log.epochUsec, node->second,
                               NodeStatus::IDLE,
                               static_cast<NodeStatus>(status)});
  }
  indexTransitions(log);
  return log;
}

std::vector<ActionRun> actionRuns(const Log& log, const Node& node) {
  std::vector<ActionRun> runs;
  // A run can start in the snapshot or extend through the recording tail.
  std::optional<int> start;
  if (node.initialStatus == NodeStatus::RUNNING) {
    start = -1;
  }
  auto finish = [&](int row, qint64 end) {
    const auto from = *start < 0 ? 0 : log.transitions[*start].timeUsec;
    runs.push_back({*start, row, from, end});
    start.reset();
  };
  for (int row : node.transitionRows) {
    const auto& event = log.transitions[row];
    if (event.status == NodeStatus::RUNNING) {
      if (!start) {
        start = row;
      }
    } else if (start) {
      finish(row, event.timeUsec);
    }
  }
  if (start) {
    finish(static_cast<int>(log.transitions.size()), log.durationUsec());
  }
  return runs;
}

std::vector<NodeStats> profile(const Log& log, qint64 fromUsec,
                               qint64 throughUsec) {
  std::vector<NodeStats> stats(log.nodes.size());
  throughUsec = std::min(throughUsec, log.durationUsec());
  fromUsec = std::max(qint64{0}, fromUsec);
  if (throughUsec < fromUsec) {
    return stats;
  }

  for (size_t nodeIndex = 0; nodeIndex < log.nodes.size(); ++nodeIndex) {
    const auto& node = log.nodes[nodeIndex];
    const auto& rows = node.transitionRows;
    auto& entry = stats[nodeIndex];
    auto event = std::lower_bound(rows.begin(), rows.end(), fromUsec,
                                  [&log](int row, qint64 usec) {
                                    return log.transitions[row].timeUsec < usec;
                                  });
    auto status = event == rows.begin()
                      ? node.initialStatus
                      : log.transitions[*std::prev(event)].status;
    qint64 cursor = fromUsec;
    for (; event != rows.end(); ++event) {
      const auto& transition = log.transitions[*event];
      if (transition.timeUsec > throughUsec) {
        break;
      }
      if (status == NodeStatus::RUNNING) {
        entry.runningUsec += transition.timeUsec - cursor;
      }
      cursor = transition.timeUsec;
      status = transition.status;
      ++entry.statusCounts[static_cast<size_t>(status)];
    }
    if (status == NodeStatus::RUNNING) {
      entry.runningUsec += throughUsec - cursor;
    }
  }
  return stats;
}

}  // namespace Replay
