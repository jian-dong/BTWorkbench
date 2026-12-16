#include "btlog_codec.h"

#include <QIODevice>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtEndian>
#include <limits>
#include <stdexcept>

namespace BtLog {
namespace {
constexpr char FileMagic[] = "BTCPP4-FileLogger2";
constexpr char ProtocolVersion = 1;
constexpr qsizetype MagicBytes = sizeof(FileMagic) - 1;
constexpr qsizetype LengthOffset = MagicBytes + 1;
constexpr qsizetype XmlOffset = LengthOffset + sizeof(qint32);
constexpr qsizetype EpochBytes = sizeof(qint64);
constexpr qsizetype TimeBytes = 6;
constexpr qsizetype StatusOffset = TimeBytes + sizeof(quint16);
constexpr qsizetype RecordBytes = StatusOffset + 1;
// XML comments leave FileLogger2 readers and transition rows unchanged.
// The payload contains numeric data only.
constexpr QByteArrayView MetadataPrefix("\n<!--bt-workbench-v1 ");
constexpr QByteArrayView MetadataEnd("-->");
constexpr QByteArrayView DurationKey("\"duration_usec\":\"");
constexpr qsizetype DurationDigits = 19;

QByteArray durationField(qint64 usec) {
  return QByteArray::number(usec).rightJustified(DurationDigits, '0');
}

RecordingInfo decodeInfo(QByteArrayView json) {
  const auto object = QJsonDocument::fromJson(json.toByteArray()).object();
  RecordingInfo info;
  bool valid = false;
  info.durationUsec =
      object.value("duration_usec").toString().toLongLong(&valid);
  if (!valid || info.durationUsec < 0 || info.durationUsec > MaxTimeUsec ||
      !object.value("initial").isObject()) {
    throw std::runtime_error("Invalid recording metadata");
  }
  const auto initial = object.value("initial").toObject();
  for (auto it = initial.begin(); it != initial.end(); ++it) {
    bool ok = false;
    const auto uid = it.key().toUShort(&ok);
    const int status = it.value().toInt(-1);
    if (!ok || status < 0 ||
        status > static_cast<int>(BT::NodeStatus::SKIPPED) ||
        !info.initial.emplace(uid, static_cast<BT::NodeStatus>(status))
             .second) {
      throw std::runtime_error("Invalid recording initial state");
    }
  }
  return info;
}
}  // namespace

Header readHeader(QByteArrayView file) {
  if (!file.startsWith(FileMagic)) {
    throw std::runtime_error("Expected a BehaviorTree.CPP FileLogger2 .btlog");
  }
  if (file.size() < XmlOffset + EpochBytes) {
    throw std::runtime_error("The .btlog header is truncated");
  }
  if (file[MagicBytes] != ProtocolVersion) {
    throw std::runtime_error("This .btlog protocol version is unsupported");
  }
  const auto xmlSize = qFromLittleEndian<qint32>(file.data() + LengthOffset);
  if (xmlSize <= 0 || xmlSize > file.size() - XmlOffset - EpochBytes) {
    throw std::runtime_error(
        "The .btlog XML length does not match the file size");
  }
  const auto epochOffset = XmlOffset + xmlSize;
  Header header{file.sliced(XmlOffset, xmlSize),
                qFromLittleEndian<qint64>(file.data() + epochOffset),
                file.sliced(epochOffset + EpochBytes), std::nullopt};
  const auto marker = header.treeXml.lastIndexOf(MetadataPrefix);
  if (marker >= 0 && header.treeXml.endsWith(MetadataEnd)) {
    const auto json = header.treeXml.sliced(marker + MetadataPrefix.size());
    header.recording = decodeInfo(json.first(json.size() - MetadataEnd.size()));
    header.treeXml = header.treeXml.first(marker);
  }
  return header;
}

qint64 writeRecordingHeader(QIODevice& file, QByteArrayView treeXml,
                            qint64 epochUsec, const RecordingInfo& recording) {
  if (treeXml.isEmpty() || recording.durationUsec < 0 ||
      recording.durationUsec > MaxTimeUsec) {
    return -1;
  }
  QJsonObject initial;
  for (const auto& [uid, status] : recording.initial) {
    initial.insert(QString::number(uid), static_cast<int>(status));
  }
  QJsonObject info{
      {"initial", initial},
      {"duration_usec",
       QString::fromLatin1(durationField(recording.durationUsec))}};
  QByteArray xml = treeXml.toByteArray();
  xml.append(MetadataPrefix);
  xml.append(QJsonDocument(info).toJson(QJsonDocument::Compact));
  xml.append(MetadataEnd);
  const auto header = writeHeader(xml, epochUsec);
  const auto key = header.lastIndexOf(DurationKey);
  if (key < 0 || file.write(header) != header.size()) {
    return -1;
  }
  return key + DurationKey.size();
}

bool writeDuration(QIODevice& file, qint64 offset, qint64 durationUsec) {
  return durationUsec >= 0 && durationUsec <= MaxTimeUsec &&
         file.seek(offset) &&
         file.write(durationField(durationUsec)) == DurationDigits;
}

QByteArray writeHeader(QByteArrayView treeXml, qint64 epochUsec) {
  if (treeXml.isEmpty() ||
      treeXml.size() > std::numeric_limits<qint32>::max()) {
    return {};
  }
  QByteArray header(FileMagic, MagicBytes);
  header.append(ProtocolVersion);
  char length[sizeof(qint32)];
  qToLittleEndian<qint32>(treeXml.size(), length);
  header.append(length, sizeof(length));
  header.append(treeXml.data(), treeXml.size());

  char time[EpochBytes];
  qToLittleEndian<qint64>(epochUsec, time);
  header.append(time, EpochBytes);
  return header;
}

Transitions::Transitions(QByteArrayView records) : _records(records) {
  if (records.size() % RecordBytes != 0) {
    throw std::runtime_error("The log ends with an incomplete transition");
  }
}

qsizetype Transitions::size() const { return _records.size() / RecordBytes; }

void Transitions::visit(const std::function<bool(quint16)>& knownUid,
                        const std::function<void(Transition)>& consume) const {
  for (qsizetype offset = 0; offset < _records.size(); offset += RecordBytes) {
    const auto* record = _records.data() + offset;
    const auto uid = qFromLittleEndian<quint16>(record + TimeBytes);
    if (!knownUid(uid)) {
      throw std::runtime_error("A transition refers to an unknown node ID");
    }
    const auto status = static_cast<quint8>(record[StatusOffset]);
    if (status > static_cast<quint8>(BT::NodeStatus::SKIPPED)) {
      throw std::runtime_error("The log contains an unknown node status");
    }
    if (consume) {
      const auto usec =
          qFromLittleEndian<quint32>(record) +
          (static_cast<qint64>(qFromLittleEndian<quint16>(record + 4)) << 32);
      consume({usec, uid, static_cast<BT::NodeStatus>(status)});
    }
  }
}

}  // namespace BtLog
