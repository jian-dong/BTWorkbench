#ifndef BTLOG_CODEC_H
#define BTLOG_CODEC_H

#include <behaviortree_cpp/basic_types.h>

#include <QByteArray>
#include <QByteArrayView>
#include <functional>
#include <map>
#include <optional>

class QIODevice;

namespace BtLog {

constexpr qint64 MaxTimeUsec = (qint64{1} << 48) - 1;

struct RecordingInfo {
  std::map<quint16, BT::NodeStatus> initial;
  qint64 durationUsec = 0;
};

struct Header {
  QByteArrayView treeXml;
  qint64 epochUsec;
  QByteArrayView records;
  std::optional<RecordingInfo> recording;
};

// The returned views borrow the file contents.
Header readHeader(QByteArrayView file);
QByteArray writeHeader(QByteArrayView treeXml, qint64 epochUsec);
// Reserve a fixed-width field so a streamed recording can be finalized in
// place.
qint64 writeRecordingHeader(QIODevice& file, QByteArrayView treeXml,
                            qint64 epochUsec, const RecordingInfo& recording);
bool writeDuration(QIODevice& file, qint64 offset, qint64 durationUsec);

struct Transition {
  qint64 timeUsec;
  quint16 uid;
  BT::NodeStatus status;
};

// A checked view of the records shared by FileLogger2 and Groot2Publisher.
class Transitions {
 public:
  explicit Transitions(QByteArrayView records);
  qsizetype size() const;
  void visit(const std::function<bool(quint16)>& knownUid,
             const std::function<void(Transition)>& consume = {}) const;

 private:
  QByteArrayView _records;
};

}  // namespace BtLog

#endif  // BTLOG_CODEC_H
