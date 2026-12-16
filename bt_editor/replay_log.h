#ifndef REPLAY_LOG_H
#define REPLAY_LOG_H

#include <array>
#include <optional>

#include "runtime_tree.h"

class QIODevice;

namespace Replay {

constexpr size_t StatusCount = 5;

struct Node {
  int subtree;
  int index;
  int uid;
  QString instanceName;
  QString registrationId;
  NodeStatus initialStatus;
  std::vector<int> transitionRows;
  NodeType type = NodeType::UNDEFINED;
};

struct Transition {
  qint64 timeUsec;
  int node;
  NodeStatus previous;
  NodeStatus status;
};

struct NodeState {
  int index;
  NodeStatus previous;
  NodeStatus current;
};

struct Log {
  struct AlternateClock {
    std::vector<qint64> times;
    qint64 durationUsec;
  };
  std::vector<RuntimeSubtree> subtrees;
  std::vector<Node> nodes;
  std::vector<Transition> transitions;
  std::unordered_map<int, QString> annotations;
  qint64 epochUsec = 0;
  std::optional<qint64> recordedDurationUsec;
  qint64 durationUsec() const;
  std::optional<AlternateClock> alternate;
  bool simulationTime = false;
  bool loadSimulationClock(QIODevice& samples);
  void switchClock();
  qint64 wallTimeUsec(int row) const;
};

struct DatabaseSession {
  qint64 id;
  QString date;
};

struct ActionRun {
  int row;
  int endRow;
  qint64 from;
  qint64 through;
};

std::vector<ActionRun> actionRuns(const Log& log, const Node& node);

struct NodeStats {
  qint64 runningUsec = 0;
  std::array<int, StatusCount> statusCounts{};
};

Log read(const QByteArray& content);
std::vector<DatabaseSession> databaseSessions(const QString& path);
Log readDatabase(const QString& path, qint64 sessionId);
std::vector<NodeStats> profile(const Log& log, qint64 fromUsec,
                               qint64 throughUsec);
bool writeQueryJson(QIODevice& output, const Log& log,
                    const std::vector<int>& rows);

}  // namespace Replay

#endif  // REPLAY_LOG_H
