#ifndef ROS_CLOCK_CAPTURE_H
#define ROS_CLOCK_CAPTURE_H

#include <QObject>
#include <QProcess>
#include <QSaveFile>
#include <deque>
#include <memory>

// Optional subscriber. The publisher and the primary log always use wall time.
class RosClockCapture : public QObject {
  Q_OBJECT

 public:
  using QObject::QObject;
  ~RosClockCapture() override;
  bool ready() const { return !_recent.empty(); }
  void setEnabled(bool enabled);
  void startRecording(const QString& path, qint64 epochUsec);
  void finishRecording(bool saved);

 signals:
  void sampleAvailable();
  void failed(const QString& message);

 private:
  void readSamples();
  void fail(const QString& message);
  QProcess _subscriber;
  std::deque<QByteArray> _recent;
  std::unique_ptr<QSaveFile> _file;
};

#endif
