#include "ros_clock_capture.h"

#include <QFile>
#include <QFileInfo>

RosClockCapture::~RosClockCapture() { setEnabled(false); }

void RosClockCapture::setEnabled(bool enabled) {
  if (!enabled) {
    _subscriber.disconnect(this);
    if (_subscriber.state() != QProcess::NotRunning) {
      _subscriber.terminate();
      if (!_subscriber.waitForFinished(250)) {
        _subscriber.kill();
        _subscriber.waitForFinished(250);
      }
    }
    _recent.clear();
    _file.reset();
    return;
  }
  QFile script(":/ros_clock.py");
  if (!script.open(QIODevice::ReadOnly)) {
    fail(script.errorString());
    return;
  }
  connect(&_subscriber, &QProcess::readyReadStandardOutput, this,
          &RosClockCapture::readSamples);
  connect(&_subscriber, &QProcess::errorOccurred, this,
          [this] { fail(_subscriber.errorString()); });
  connect(&_subscriber, &QProcess::finished, this, [this] {
    fail(QString::fromUtf8(_subscriber.readAllStandardError())
             .trimmed()
             .section('\n', -1));
  });
  _subscriber.start("python3",
                    {"-u", "-c", QString::fromUtf8(script.readAll())});
}

void RosClockCapture::fail(const QString& message) {
  setEnabled(false);
  emit failed(tr("ROS 2 clock unavailable. Using wall time. %1").arg(message));
}

void RosClockCapture::readSamples() {
  while (_subscriber.canReadLine()) {
    const auto line = _subscriber.readLine();
    if (!line.isEmpty() && line[0] >= '0' && line[0] <= '9') {
      if (_file && _file->write(line) != line.size()) {
        fail(_file->errorString());
        return;
      }
      // Retain a short pre-roll so the publisher's start epoch is bracketed
      // even when the start reply arrives after several clock samples.
      _recent.push_back(line);
      if (_recent.size() == 1) {
        emit sampleAvailable();
      } else if (_recent.size() > 200) {
        _recent.pop_front();
      }
    }
  }
}

void RosClockCapture::startRecording(const QString& path, qint64 epochUsec) {
  if (!ready()) {
    return;
  }
  const auto sidecar = path + ".clock.csv";
  QFile previous(sidecar);
  if (previous.exists() &&
      (!QFileInfo(previous).isFile() || !previous.open(QIODevice::ReadOnly) ||
       !previous.peek(32).startsWith("bt-workbench-clock-v1,"))) {
    fail(tr("The clock file already exists."));
    return;
  }
  previous.close();
  _file = std::make_unique<QSaveFile>(sidecar);
  if (!_file->open(QIODevice::WriteOnly)) {
    fail(_file->errorString());
    return;
  }
  const auto header =
      "bt-workbench-clock-v1," + QByteArray::number(epochUsec) + '\n';
  if (_file->write(header) != header.size()) {
    fail(_file->errorString());
    return;
  }
  auto first = _recent.end() - 1;
  while (first != _recent.begin() &&
         first->left(first->indexOf(',')).toLongLong() > epochUsec) {
    --first;
  }
  for (; first != _recent.end(); ++first) {
    if (_file->write(*first) != first->size()) {
      fail(_file->errorString());
      return;
    }
  }
}

void RosClockCapture::finishRecording(bool saved) {
  if (_file && saved && !_file->commit()) {
    fail(_file->errorString());
  }
  _file.reset();
}
