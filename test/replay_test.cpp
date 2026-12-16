#include <behaviortree_cpp/loggers/bt_file_logger_v2.h>
#include <behaviortree_cpp/loggers/bt_sqlite_logger.h>

#include <QAbstractScrollArea>
#include <QBuffer>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QSlider>
#include <QSpinBox>
#include <QTabWidget>
#include <QTableView>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QToolButton>
#include <QtEndian>

#include "bt_editor/btlog_codec.h"
#include "bt_editor/sidepanel_replay.h"
#include "groot_test_base.h"

namespace {

const char* RuntimeXml = R"(
<root BTCPP_format="4">
  <BehaviorTree ID="Main">
    <Sequence _uid="1">
      <AlwaysSuccess name="Alpha" _uid="2"/>
      <AlwaysFailure name="Beta" _uid="3"/>
    </Sequence>
  </BehaviorTree>
</root>)";

void appendTransition(QByteArray& content, quint64 usec, quint16 uid,
                      NodeStatus status) {
  char record[9]{};
  qToLittleEndian<quint32>(usec, record);
  qToLittleEndian<quint16>(usec >> 32, record + 4);
  qToLittleEndian(uid, record + 6);
  record[8] = static_cast<char>(status);
  content.append(record, sizeof(record));
}

QByteArray testLog() {
  auto content = BtLog::writeHeader(RuntimeXml, 10000000);
  appendTransition(content, 0, 2, NodeStatus::RUNNING);
  appendTransition(content, 100000, 3, NodeStatus::SKIPPED);
  appendTransition(content, 500000, 2, NodeStatus::SUCCESS);
  appendTransition(content, 800000, 3, NodeStatus::FAILURE);
  appendTransition(content, 1000000, 2, NodeStatus::IDLE);
  return content;
}

}  // namespace

class ReplayTest : public GrootTestBase {
 protected:
  void SetUp() override;
};

void ReplayTest::SetUp() {
  main_win = std::make_unique<MainWindow>(GraphicMode::REPLAY, nullptr);
  main_win->resize(1200, 800);
  main_win->show();
}

TEST_F(ReplayTest, basicLoad) {
  auto sidepanel_replay =
      main_win->findChild<SidepanelReplay*>("SidepanelReplay");
  ASSERT_TRUE(sidepanel_replay) << "Can't get pointer to SidepanelReplay";

  const auto log = testLog();
  QString error;
  ASSERT_TRUE(sidepanel_replay->loadLog(log, &error)) << qPrintable(error);

  ASSERT_EQ(sidepanel_replay->transitionsCount(), size_t(5));
}

TEST_F(ReplayTest, actionNavigationKeepsTheOriginalEventRows) {
  auto* panel = main_win->findChild<SidepanelReplay*>();
  auto bytes = BtLog::writeHeader(RuntimeXml, 10000000);
  appendTransition(bytes, 0, 1, NodeStatus::RUNNING);
  appendTransition(bytes, 100000, 2, NodeStatus::RUNNING);
  appendTransition(bytes, 200000, 2, NodeStatus::SUCCESS);
  appendTransition(bytes, 300000, 3, NodeStatus::RUNNING);
  appendTransition(bytes, 400000, 3, NodeStatus::FAILURE);
  ASSERT_TRUE(panel->loadLog(bytes));
  auto* actions = panel->findChild<QCheckBox*>("actionsOnly");
  auto* follow = panel->findChild<QCheckBox*>("followAction");
  auto* prev = panel->findChild<QToolButton*>("previousAction");
  auto* next = panel->findChild<QToolButton*>("nextAction");
  auto* spans = panel->findChild<QAbstractScrollArea*>("actionTimeline");
  auto* table = panel->findChild<QTableView*>("tableView");
  auto* row = panel->findChild<QSpinBox*>("spinBox");
  ASSERT_TRUE(actions && follow && prev && next && spans);
  QSignalSpy focus(panel, SIGNAL(focusAction(QString, int)));
  ASSERT_TRUE(focus.isValid());
  actions->click();
  EXPECT_EQ(table->model()->rowCount(), 4);
  EXPECT_EQ(row->value(), 0);
  EXPECT_FALSE(prev->isEnabled());
  next->click();
  EXPECT_EQ(row->value(), 1);
  ASSERT_FALSE(focus.isEmpty());
  EXPECT_EQ(focus.last().at(1).toInt(), 2);
  next->click();
  EXPECT_EQ(row->value(), 3);
  EXPECT_FALSE(next->isEnabled());
  prev->click();
  EXPECT_EQ(row->value(), 1);
  follow->click();
  row->setValue(3);
  EXPECT_EQ(focus.last().at(1).toInt(), 3);
  panel->findChild<QLineEdit*>("lineEditExclude")->setText("Beta");
  EXPECT_EQ(table->model()->rowCount(), 2);
  prev->click();
  EXPECT_EQ(row->value(), 1);
  EXPECT_FALSE(next->isEnabled());
  EXPECT_FALSE(spans->isHidden());
  auto* plot = spans->viewport();
  row->setValue(4);
  QTest::mouseClick(plot, Qt::LeftButton, Qt::NoModifier,
                    QPoint(plot->width() * 3 / 5, 8));
  EXPECT_EQ(row->value(), 1);
}

TEST_F(ReplayTest, switchesBetweenWallAndSampledSimulationTime) {
  QTemporaryDir directory;
  const auto path = directory.filePath("timed.btlog");
  QFile file(path);
  ASSERT_TRUE(file.open(QIODevice::WriteOnly));
  ASSERT_GT(
      BtLog::writeRecordingHeader(file, RuntimeXml, 10000000, {{}, 1000000}),
      0);
  QByteArray records;
  appendTransition(records, 250000, 2, NodeStatus::RUNNING);
  appendTransition(records, 500000, 2, NodeStatus::SUCCESS);
  appendTransition(records, 750000, 3, NodeStatus::RUNNING);
  ASSERT_EQ(file.write(records), records.size());
  file.close();
  QFile clock(path + ".clock.csv");
  ASSERT_TRUE(clock.open(QIODevice::WriteOnly));
  clock.write(
      "bt-workbench-clock-v1,10000000\n"
      "9999000,5000000\n10250000,5500000\n10500000,6000000\n"
      "10750000,6000000\n11000000,6500000\n");
  clock.close();
  auto* panel = main_win->findChild<SidepanelReplay*>();
  ASSERT_TRUE(panel->openLogFile(path));
  auto* source = panel->findChild<QComboBox*>("replayClock");
  ASSERT_TRUE(source && source->isEnabled());
  auto* table = panel->findChild<QTableView*>("tableView");
  auto* through = panel->findChild<QDoubleSpinBox*>("timeThrough");
  auto timeAt = [table](int row) {
    return table->model()->index(row, 0).data().toDouble();
  };
  EXPECT_DOUBLE_EQ(timeAt(1), 0.5);
  source->setCurrentIndex(1);
  EXPECT_DOUBLE_EQ(through->value(), 1.5);
  EXPECT_DOUBLE_EQ(timeAt(0), 0.5);
  EXPECT_DOUBLE_EQ(timeAt(1), 1.0);
  EXPECT_DOUBLE_EQ(timeAt(2), 1.0);
  source->setCurrentIndex(0);
  EXPECT_DOUBLE_EQ(timeAt(0), 0.25);
  EXPECT_DOUBLE_EQ(through->value(), 1.0);

  for (const auto& data :
       {"bt-workbench-clock-v1,9000000\n10000000,1\n11000000,2\n",
        "bt-workbench-clock-v1,10000000\n9000000,1\n11000000,2\n",
        "bt-workbench-clock-v1,10000000\n10000000,0\n11000000,"
        "9223372036854775807\n",
        "bt-workbench-clock-v1,10000000\n10000000,0\n10200000,3\n",
        "bt-workbench-clock-v1,10000000\n10000000,3\n11000000,1\n",
        "bt-workbench-clock-v1,10000000\n10000000,bad\n"}) {
    ASSERT_TRUE(clock.open(QIODevice::WriteOnly));
    clock.write(data);
    clock.close();
    ASSERT_TRUE(panel->openLogFile(path));
    EXPECT_FALSE(source->isEnabled());
    EXPECT_DOUBLE_EQ(timeAt(2), 0.75);
  }
}

TEST_F(ReplayTest, recordedBoundsAndStatesSurviveQuietIntervalsAndExport) {
  QBuffer bytes;
  ASSERT_TRUE(bytes.open(QIODevice::WriteOnly));
  const auto durationOffset = BtLog::writeRecordingHeader(
      bytes, RuntimeXml, 12000, {{{2, NodeStatus::RUNNING}}});
  ASSERT_GT(durationOffset, 0);
  QByteArray records;
  appendTransition(records, 100, 2, NodeStatus::IDLE);
  appendTransition(records, 200, 3, NodeStatus::RUNNING);
  ASSERT_EQ(bytes.write(records), records.size());
  ASSERT_TRUE(BtLog::writeDuration(bytes, durationOffset, 500));
  const auto header = BtLog::readHeader(bytes.data());
  ASSERT_EQ(header.treeXml, QByteArrayView(RuntimeXml));
  ASSERT_EQ(header.records, QByteArrayView(records));

  const auto log = Replay::read(bytes.data());
  Replay::Timeline timeline(log);
  auto initial = timeline.reset();
  ASSERT_EQ(timeline.row(), -1);
  ASSERT_EQ(initial.at(0).at(1).current, NodeStatus::RUNNING);
  timeline.setPlaying(true, 0);
  timeline.advance(99000);
  EXPECT_EQ(timeline.row(), -1);
  timeline.advance(200000);
  EXPECT_EQ(timeline.row(), 1);
  EXPECT_TRUE(timeline.playing());
  timeline.advance(500000);
  ASSERT_FALSE(timeline.playing());
  ASSERT_TRUE(timeline.setWindow(250, 400));
  timeline.setPlaying(true, 0);
  timeline.advance(149000);
  EXPECT_TRUE(timeline.playing());
  timeline.advance(150000);
  EXPECT_FALSE(timeline.playing());
  ASSERT_TRUE(timeline.setWindow(0, 500));
  const auto back = timeline.seek(-1);
  EXPECT_EQ(back.at(0).at(0).current, NodeStatus::RUNNING);
  const auto stats = Replay::profile(log, 50, 450);
  EXPECT_EQ(stats.at(1).runningUsec, 50);
  EXPECT_EQ(stats.at(2).runningUsec, 250);
  QBuffer output;
  ASSERT_TRUE(output.open(QIODevice::WriteOnly));
  ASSERT_TRUE(Replay::writeQueryJson(output, log, {}));
  const auto json = QJsonDocument::fromJson(output.data()).object();
  EXPECT_EQ(json["recording_duration_usec"].toInteger(), 500);
  EXPECT_EQ(json["initial_states"].toObject()["2"].toString(), "RUNNING");
  EXPECT_EQ(json["final_states"].toObject()["2"].toString(), "IDLE");
  EXPECT_EQ(json["final_states"].toObject()["3"].toString(), "RUNNING");
  EXPECT_TRUE(json["transitions"].toArray().isEmpty());

  auto badUid = bytes.data();
  badUid.replace("\"2\":1", "\"9\":1");
  EXPECT_THROW(Replay::read(badUid), std::runtime_error);
  auto badDuration = bytes.data();
  badDuration[durationOffset] = 'x';
  EXPECT_THROW(Replay::read(badDuration), std::runtime_error);
  badDuration.replace(durationOffset, 19, "9223372036854775807");
  EXPECT_THROW(Replay::read(badDuration), std::runtime_error);
}

TEST_F(ReplayTest, loadFromFileDialog) {
  QTemporaryDir directory;
  ASSERT_TRUE(directory.isValid());
  const auto path = directory.filePath("async.btlog");
  QFile file(path);
  ASSERT_TRUE(file.open(QIODevice::WriteOnly));
  const auto bytes = testLog();
  ASSERT_EQ(file.write(bytes), static_cast<qint64>(bytes.size()));
  file.close();

  auto* panel = main_win->findChild<SidepanelReplay*>();
  ASSERT_TRUE(panel);
  QSignalSpy opened(panel, &SidepanelReplay::logAboutToLoad);
  QTimer driver;
  QObject::connect(&driver, &QTimer::timeout, &driver, [&] {
    if (auto* dialog =
            qobject_cast<QFileDialog*>(QApplication::activeModalWidget())) {
      auto* filename = dialog->findChild<QLineEdit*>("fileNameEdit");
      if (filename) {
        filename->setText(path);
        QMetaObject::invokeMethod(dialog, "accept");
        driver.stop();
      }
    }
  });
  QTimer::singleShot(3000, &driver, [] {
    if (auto* dialog =
            qobject_cast<QFileDialog*>(QApplication::activeModalWidget())) {
      dialog->reject();
    }
  });
  driver.start(25);
  panel->on_LoadLog();
  ASSERT_EQ(opened.count(), 0);
  ASSERT_TRUE(QTest::qWaitFor([&] { return opened.count() == 1; }));
  ASSERT_EQ(panel->transitionsCount(), size_t(5));
}

TEST_F(ReplayTest, playbackAndProfile) {
  auto* panel = main_win->findChild<SidepanelReplay*>();
  ASSERT_TRUE(panel);
  QString error;
  ASSERT_TRUE(panel->loadLog(testLog(), &error)) << qPrintable(error);
  ASSERT_EQ(panel->transitionsCount(), size_t(5));

  const auto log = Replay::read(testLog());
  ASSERT_EQ(log.transitions[1].status, NodeStatus::SKIPPED);
  ASSERT_EQ(log.transitions[2].previous, NodeStatus::RUNNING);
  ASSERT_EQ(log.nodes[log.transitions[0].node].instanceName, QString("Alpha"));

  auto* filter = panel->findChild<QLineEdit*>("lineEditFilter");
  auto* from = panel->findChild<QDoubleSpinBox*>("timeFrom");
  auto* through = panel->findChild<QDoubleSpinBox*>("timeThrough");
  auto* table = panel->findChild<QTableView*>("tableView");
  auto* profile = panel->findChild<QPushButton*>("profileButton");
  auto* speed = panel->findChild<QComboBox*>("playSpeed");
  auto* play = panel->findChild<QPushButton*>("pushButtonPlay");
  auto* timeline = panel->findChild<QSlider*>("timeSlider");
  ASSERT_TRUE(filter && from && through && table && profile && speed && play &&
              timeline);
  ASSERT_EQ(table->model()->rowCount(), 5);
  ASSERT_EQ(table->model()->index(1, 3).data().toString(), QString("SKIPPED"));

  auto tree = getAbstractTree("Main");
  const auto* beta = tree.findFirstNode("Beta");
  ASSERT_TRUE(beta && beta->graphic_node);
  auto* betaModel = beta->graphic_node->nodeDataModel();
  const auto idleColor = betaModel->nodeStyle().NormalBoundaryColor;
  timeline->setValue(3);
  ASSERT_TRUE(betaModel->nodeStyle().NormalBoundaryColor != idleColor);
  timeline->setValue(0);
  ASSERT_EQ(betaModel->nodeStyle().NormalBoundaryColor, idleColor);

  filter->setText("alPHA");
  ASSERT_EQ(table->model()->rowCount(), 3);
  from->setValue(0.25);
  through->setValue(0.75);
  ASSERT_EQ(table->model()->rowCount(), 1);
  ASSERT_EQ(table->model()->index(0, 3).data().toString(), QString("SUCCESS"));

  int rows = -1;
  double runningTime = -1;
  int successes = -1;
  QTimer::singleShot(0, [&] {
    if (auto* dialog =
            qobject_cast<QDialog*>(QApplication::activeModalWidget())) {
      if (const auto* details = dialog->findChild<QTableView*>()) {
        rows = details->model()->rowCount();
        runningTime = details->model()->index(0, 3).data().toDouble();
        successes = details->model()->index(0, 7).data().toInt();
      }
      dialog->accept();
    }
  });
  QTest::mouseClick(profile, Qt::LeftButton);
  ASSERT_EQ(rows, 1);
  ASSERT_EQ(runningTime, 250.0);
  ASSERT_EQ(successes, 1);

  speed->setCurrentIndex(speed->findData(8.0));
  QTest::mouseClick(play, Qt::LeftButton);
  ASSERT_TRUE(play->isChecked());
  ASSERT_TRUE(QTest::qWaitFor([&] { return !play->isChecked(); }, 800));
  ASSERT_EQ(timeline->value(), 4);
  filter->clear();

  const auto stats = Replay::profile(log, 0, 1000000);
  const auto& alpha = stats[log.transitions[0].node];
  ASSERT_EQ(alpha.runningUsec, qint64(500000));
  ASSERT_EQ(alpha.statusCounts[static_cast<size_t>(NodeStatus::IDLE)], 1);
  ASSERT_EQ(alpha.statusCounts[static_cast<size_t>(NodeStatus::RUNNING)], 1);
  ASSERT_EQ(alpha.statusCounts[static_cast<size_t>(NodeStatus::SUCCESS)], 1);
}

TEST_F(ReplayTest, filteredExportAndTimelineWindow) {
  auto* panel = main_win->findChild<SidepanelReplay*>();
  ASSERT_TRUE(panel);
  QString error;
  ASSERT_TRUE(panel->loadLog(testLog(), &error)) << qPrintable(error);
  auto* include = panel->findChild<QLineEdit*>("lineEditFilter");
  auto* exclude = panel->findChild<QLineEdit*>("lineEditExclude");
  auto* from = panel->findChild<QDoubleSpinBox*>("timeFrom");
  auto* through = panel->findChild<QDoubleSpinBox*>("timeThrough");
  auto* table = panel->findChild<QTableView*>("tableView");
  auto* range = panel->findChild<QPushButton*>("timelineRangeButton");
  auto* full = panel->findChild<QPushButton*>("timelineResetButton");
  auto* zoomIn = panel->findChild<QToolButton*>("timelineZoomIn");
  auto* zoomOut = panel->findChild<QToolButton*>("timelineZoomOut");
  auto* timeline = panel->findChild<QSlider*>("timeSlider");
  auto* spin = panel->findChild<QSpinBox*>("spinBox");
  auto* speed = panel->findChild<QComboBox*>("playSpeed");
  auto* play = panel->findChild<QPushButton*>("pushButtonPlay");
  auto* exportButton = panel->findChild<QPushButton*>("exportButton");
  ASSERT_TRUE(include && exclude && from && through && table && range && full &&
              zoomIn && zoomOut && timeline && spin && speed && play &&
              exportButton);

  exclude->setText("bETA");
  ASSERT_EQ(table->model()->rowCount(), 3);
  include->setText("Always");
  from->setValue(0.25);
  through->setValue(0.75);
  ASSERT_EQ(table->model()->rowCount(), 1);
  ASSERT_EQ(table->model()->index(0, 1).data().toString(), QString("Alpha"));

  QTemporaryDir directory;
  ASSERT_TRUE(directory.isValid());
  const auto path = directory.filePath("filtered.json");
  QTimer driver;
  QObject::connect(&driver, &QTimer::timeout, &driver, [&] {
    if (auto* dialog =
            qobject_cast<QFileDialog*>(QApplication::activeModalWidget())) {
      if (auto* filename = dialog->findChild<QLineEdit*>("fileNameEdit")) {
        filename->setText(path);
        QMetaObject::invokeMethod(dialog, "accept");
        driver.stop();
      }
    }
  });
  QTimer::singleShot(3000, &driver, [] {
    if (auto* dialog =
            qobject_cast<QFileDialog*>(QApplication::activeModalWidget())) {
      dialog->reject();
    }
  });
  driver.start(25);
  QTest::mouseClick(exportButton, Qt::LeftButton);
  driver.stop();

  QFile file(path);
  ASSERT_TRUE(file.open(QIODevice::ReadOnly));
  const auto query = QJsonDocument::fromJson(file.readAll()).object();
  ASSERT_EQ(query.value("schema").toString(),
            QString("bt-workbench.transition-query/1"));
  ASSERT_EQ(query.value("recording_epoch_usec").toInteger(), qint64(10000000));
  ASSERT_EQ(query.value("transition_count").toInt(), 1);
  const auto transitions = query.value("transitions").toArray();
  ASSERT_EQ(transitions.size(), 1);
  const auto transition = transitions.at(0).toObject();
  ASSERT_EQ(transition.value("node_name").toString(), QString("Alpha"));
  ASSERT_EQ(transition.value("tree_instance").toString(), QString("Main"));
  ASSERT_EQ(transition.value("uid").toInt(), 2);
  ASSERT_EQ(transition.value("time_usec").toInteger(), qint64(500000));
  ASSERT_EQ(transition.value("previous").toString(), QString("RUNNING"));
  ASSERT_EQ(transition.value("status").toString(), QString("SUCCESS"));

  auto log = Replay::read(testLog());
  log.annotations.emplace(2, QStringLiteral("Line 1\nLine 2"));
  QBuffer annotated;
  ASSERT_TRUE(annotated.open(QIODevice::WriteOnly));
  ASSERT_TRUE(Replay::writeQueryJson(annotated, log, {2}));
  const auto annotatedRows = QJsonDocument::fromJson(annotated.data())
                                 .object()
                                 .value("transitions")
                                 .toArray();
  ASSERT_EQ(annotatedRows.size(), 1);
  ASSERT_EQ(annotatedRows.at(0).toObject().value("annotation").toString(),
            QString("Line 1\nLine 2"));

  QTimer::singleShot(0, [&] {
    if (auto* dialog =
            qobject_cast<QDialog*>(QApplication::activeModalWidget())) {
      auto* start = dialog->findChild<QDoubleSpinBox*>("timelineFrom");
      auto* end = dialog->findChild<QDoubleSpinBox*>("timelineThrough");
      auto* controls = dialog->findChild<QDialogButtonBox*>();
      if (start && end && controls) {
        start->setValue(0.05);
        end->setValue(0.85);
        controls->button(QDialogButtonBox::Ok)->click();
      } else {
        dialog->reject();
      }
    }
  });
  QTest::mouseClick(range, Qt::LeftButton);
  ASSERT_EQ(timeline->minimum(), 1);
  ASSERT_EQ(timeline->maximum(), 3);
  ASSERT_EQ(timeline->value(), 1);
  ASSERT_EQ(table->model()->rowCount(), 1);
  ASSERT_EQ(from->value(), 0.25);
  ASSERT_EQ(through->value(), 0.75);

  speed->setCurrentIndex(speed->findData(8.0));
  QTest::mouseClick(play, Qt::LeftButton);
  ASSERT_TRUE(QTest::qWaitFor([&] { return !play->isChecked(); }, 800));
  ASSERT_EQ(timeline->value(), 3);
  QTest::mouseClick(play, Qt::LeftButton);
  ASSERT_EQ(timeline->value(), 1);
  ASSERT_TRUE(QTest::qWaitFor([&] { return !play->isChecked(); }, 800));
  ASSERT_EQ(timeline->value(), 3);

  spin->setValue(4);
  ASSERT_EQ(timeline->maximum(), 4);
  ASSERT_EQ(timeline->value(), 4);
  QTest::mouseClick(full, Qt::LeftButton);
  ASSERT_EQ(timeline->minimum(), 0);
  ASSERT_EQ(timeline->maximum(), 4);
  ASSERT_EQ(table->model()->rowCount(), 1);

  spin->setValue(2);
  QTest::mouseClick(zoomIn, Qt::LeftButton);
  ASSERT_EQ(timeline->minimum(), 2);
  ASSERT_EQ(timeline->maximum(), 2);
  QTest::mouseClick(zoomOut, Qt::LeftButton);
  ASSERT_EQ(timeline->minimum(), 0);
  ASSERT_EQ(timeline->maximum(), 4);
  exclude->clear();
  include->clear();
}

TEST_F(ReplayTest, actualFileLogger) {
  QTemporaryDir directory;
  ASSERT_TRUE(directory.isValid());
  const auto path = directory.filePath("execution.btlog");
  BT::BehaviorTreeFactory factory;
  auto tree = factory.createTreeFromText(R"(
      <root BTCPP_format="4" main_tree_to_execute="Main">
        <BehaviorTree ID="Main">
          <Sequence>
            <SubTree ID="Branch" name="First"/>
            <SubTree ID="Branch" name="Second"/>
          </Sequence>
        </BehaviorTree>
        <BehaviorTree ID="Branch">
          <AlwaysSuccess name="Complete"/>
        </BehaviorTree>
      </root>)");
  {
    BT::FileLogger2 logger(tree,
                           std::filesystem::u8path(path.toUtf8().constData()));
    ASSERT_EQ(tree.tickExactlyOnce(), NodeStatus::SUCCESS);
  }

  QFile file(path);
  ASSERT_TRUE(file.open(QIODevice::ReadOnly));
  const auto content = file.readAll();
  const auto log = Replay::read(content);
  ASSERT_EQ(log.subtrees.size(), size_t(3));
  ASSERT_TRUE(log.subtrees[1].name != log.subtrees[2].name);
  ASSERT_EQ(log.nodes.size(), size_t(5));
  bool hasFirstSuccess = false;
  bool hasSecondSuccess = false;
  for (const auto& event : log.transitions) {
    const auto& node = log.nodes[event.node];
    if (node.instanceName == "Complete" &&
        event.status == NodeStatus::SUCCESS) {
      hasFirstSuccess |= node.subtree == 1;
      hasSecondSuccess |= node.subtree == 2;
    }
  }
  ASSERT_TRUE(hasFirstSuccess);
  ASSERT_TRUE(hasSecondSuccess);

  auto* panel = main_win->findChild<SidepanelReplay*>();
  ASSERT_TRUE(panel);
  QString error;
  ASSERT_TRUE(panel->openLogFile(path, &error)) << qPrintable(error);
  ASSERT_EQ(panel->transitionsCount(), log.transitions.size());
  auto* tabs = main_win->findChild<QTabWidget*>("tabWidget");
  ASSERT_TRUE(tabs);
  ASSERT_EQ(tabs->count(), 3);
  ASSERT_EQ(tabs->tabText(1), log.subtrees[1].name);
  auto* table = panel->findChild<QTableView*>("tableView");
  ASSERT_TRUE(table);
  for (int row = 0; row < table->model()->rowCount(); ++row) {
    const auto index = table->model()->index(row, 1);
    if (index.data(Qt::ToolTipRole)
            .toString()
            .contains(log.subtrees[2].name + " / Complete")) {
      table->setCurrentIndex(index);
      break;
    }
  }
  ASSERT_EQ(tabs->tabText(tabs->currentIndex()), log.subtrees[2].name);
}

TEST_F(ReplayTest, actualSqliteLogger) {
  QTemporaryDir directory;
  ASSERT_TRUE(directory.isValid());
  const auto path = directory.filePath("execution.btdb");
  BT::BehaviorTreeFactory factory;
  for (bool append : {false, true}) {
    auto tree = factory.createTreeFromText(R"(
          <root BTCPP_format="4">
            <BehaviorTree ID="Main">
              <AlwaysSuccess name="Complete"/>
            </BehaviorTree>
          </root>)");
    BT::SqliteLogger logger(
        tree, std::filesystem::u8path(path.toUtf8().constData()), append);
    logger.execSqlStatement("PRAGMA busy_timeout=1000");
    logger.setAdditionalCallback(
        [append](BT::Duration, const BT::TreeNode&, NodeStatus, NodeStatus) {
          return append ? "Second recording" : "First recording";
        });
    ASSERT_EQ(tree.tickExactlyOnce(), NodeStatus::SUCCESS);
    const auto id = Replay::databaseSessions(path).front().id;
    ASSERT_TRUE(QTest::qWaitFor(
        [&] { return !Replay::readDatabase(path, id).transitions.empty(); },
        1000));
  }

  const auto sessions = Replay::databaseSessions(path);
  ASSERT_EQ(sessions.size(), size_t(2));
  const auto recent = Replay::readDatabase(path, sessions.front().id);
  const auto older = Replay::readDatabase(path, sessions.back().id);
  ASSERT_EQ(recent.annotations.at(0), QString("Second recording"));
  ASSERT_EQ(older.annotations.at(0), QString("First recording"));
  ASSERT_EQ(recent.nodes.front().instanceName, QString("Complete"));
  ASSERT_EQ(recent.transitions.front().timeUsec, qint64(0));
  ASSERT_EQ(recent.transitions.front().status, NodeStatus::SUCCESS);

  auto* panel = main_win->findChild<SidepanelReplay*>();
  auto* table = panel ? panel->findChild<QTableView*>("tableView") : nullptr;
  ASSERT_TRUE(table);
  QSignalSpy opened(panel, &SidepanelReplay::logAboutToLoad);
  QTimer driver;
  QElapsedTimer dialogClock;
  bool cancel = false;
  dialogClock.start();
  QObject::connect(&driver, &QTimer::timeout, &driver, [&] {
    auto* modal = qobject_cast<QDialog*>(QApplication::activeModalWidget());
    if (!modal) {
      return;
    }
    if (dialogClock.elapsed() > 2000) {
      modal->reject();
    } else if (auto* picker = qobject_cast<QInputDialog*>(modal)) {
      if (cancel) {
        picker->reject();
        return;
      }
      auto* options = picker->findChild<QComboBox*>();
      if (options && options->count() == 2) {
        options->setCurrentIndex(1);
        picker->accept();
      }
    }
  });
  driver.start(25);
  QString error;
  const auto success = panel->openLogFile(path, &error);
  driver.stop();
  ASSERT_TRUE(success) << qPrintable(error);
  ASSERT_EQ(opened.count(), 1);
  ASSERT_EQ(panel->transitionsCount(), older.transitions.size());
  ASSERT_TRUE(table->model()
                  ->index(0, 1)
                  .data(Qt::ToolTipRole)
                  .toString()
                  .contains("First recording"));

  cancel = true;
  dialogClock.restart();
  driver.start(25);
  const auto cancelled = !panel->openLogFile(path, &error);
  driver.stop();
  ASSERT_TRUE(cancelled);
  ASSERT_TRUE(error.isEmpty());
  ASSERT_EQ(opened.count(), 1);
}

TEST_F(ReplayTest, incompleteTransitionPreservesLog) {
  auto* panel = main_win->findChild<SidepanelReplay*>();
  ASSERT_TRUE(panel);
  QString error;
  ASSERT_TRUE(panel->loadLog(testLog(), &error)) << qPrintable(error);
  ASSERT_EQ(panel->transitionsCount(), size_t(5));
  ASSERT_TRUE(!panel->loadLog(QByteArray::fromHex("080000004254464c"), &error));
  ASSERT_TRUE(error.contains("FileLogger2"));
  auto modern = testLog();
  modern.chop(1);
  ASSERT_TRUE(!panel->loadLog(modern, &error));
  ASSERT_TRUE(!error.isEmpty());
  ASSERT_EQ(panel->transitionsCount(), size_t(5));
  panel->clear();
  ASSERT_EQ(panel->transitionsCount(), size_t(0));
}

TEST_F(ReplayTest, largeReplay) {
  constexpr int NodeCount = 1024;
  constexpr int RepeatCount = 256;
  constexpr int EventCount = NodeCount * RepeatCount;
  QByteArray xml(
      "<root BTCPP_format=\"4\"><BehaviorTree ID=\"Large\"><Sequence "
      "_uid=\"1\">");
  for (int i = 0; i < NodeCount; ++i) {
    xml += "<AlwaysSuccess name=\"node_" + QByteArray::number(i) +
           "\" _uid=\"" + QByteArray::number(i + 2) + "\"/>";
  }
  xml += "</Sequence></BehaviorTree></root>";
  auto content = BtLog::writeHeader(xml, 10000000);
  content.reserve(content.size() + EventCount * 9);
  for (int i = 0; i < EventCount; ++i) {
    const int run = i / NodeCount;
    // Wrap past 32-bit microseconds to exercise all six timestamp bytes.
    appendTransition(content, quint64(i) * 20000, i % NodeCount + 2,
                     run % 2 == 0 ? NodeStatus::RUNNING : NodeStatus::SUCCESS);
  }

  auto* panel = main_win->findChild<SidepanelReplay*>();
  ASSERT_TRUE(panel);
  auto* filter = panel->findChild<QLineEdit*>("lineEditFilter");
  auto* table = panel->findChild<QTableView*>("tableView");
  auto* timeline = panel->findChild<QSlider*>("timeSlider");
  ASSERT_TRUE(filter && table && timeline);
  QElapsedTimer timer;
  timer.start();
  QString error;
  ASSERT_TRUE(panel->loadLog(content, &error)) << qPrintable(error);
  ASSERT_EQ(panel->transitionsCount(), size_t(EventCount));
  ASSERT_EQ(table->model()->rowCount(), EventCount);
  const auto loadMs = timer.restart();

  timeline->setValue(EventCount - 1);
  ASSERT_EQ(table->currentIndex().row(), EventCount - 1);
  ASSERT_EQ(table->model()->index(EventCount - 1, 0).data().toString(),
            QString("5242.860000"));
  timeline->setValue(EventCount / 3);
  ASSERT_EQ(table->currentIndex().row(), EventCount / 3);
  const auto seekMs = timer.restart();

  filter->setText("node_1023");
  ASSERT_EQ(table->model()->rowCount(), RepeatCount);
  const auto filterMs = timer.elapsed();
  qInfo().nospace() << "Replay " << NodeCount << " nodes / " << EventCount
                    << " events: " << loadMs << " ms load, " << seekMs
                    << " ms two seeks, " << filterMs << " ms name filter";
}
