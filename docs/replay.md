# Replay and profile an execution

Open **Replay** mode and choose **Load Log**. Workbench reads `.btlog` files from the pinned BehaviorTree.CPP FileLogger2 or its live monitor, and SQLite `.btdb` or `.db3` recordings with the current `Transitions` schema. For a database with multiple recordings, select a session by its ID and date. Workbench opens the database read-only.

The table lists recorded status changes. Select a row to show its state on the canvas and open the tab for that node's subtree instance. Use the slider or transition number to seek. You can play and pause the recording at speeds from 0.25× through 8×.

Use **Include by node name or type** and **Exclude by node name or type** together to select which nodes appear in the transition table. Each accepts part of an instance name or registration ID. Set **From** and **Through** above the table to filter by time. Both endpoints are inclusive. Time is relative to recording start for `.btlog` and to the first recorded transition for SQLite.

Use **Actions only** to show action nodes in the table, profile and export. The arrow buttons jump between matching action starts. **Follow action** centers the tree on the most recently activated action that is still running. The bars show running intervals for actions matching the name filters. Orange marks a currently running interval. Scroll through the lanes and click a bar to seek to its start.

The controls beside **Timeline** change the playback window independently of the table filters. Use **+** and **−** to zoom around the playhead, **Range…** to enter precise time bounds, and **Full** to restore the complete timeline. Selecting a transition outside the window pans the timeline to include it. Playback reconstructs the recorded state from all transitions, including rows hidden by filters.

For new Monitor recordings, **Start** displays the initial state before the first event. Playback and profiles include quiet intervals through the selected end time, even in a recording with zero events. The initial state adds no entries to the status counts. Earlier recordings without timing metadata keep their original first-to-last-event playback. Missing initial states and trailing time cannot be recovered from those files.

When a matching [ROS 2 clock file](monitor.md#optional-ros-2-simulation-time) is available, choose **Wall time** or **Sim time**. Changing the clock resets playback and time bounds. Each event uses the latest sample at or before its wall time. A pause can give several events the same simulation time. Their order stays intact. If samples are missing, malformed, from a different recording or go backwards, the wall-time log remains usable. Replay requires no ROS installation.

Choose **Export JSON…** to save exactly the transition rows that match the table's filters. The `bt-workbench.transition-query/1` document includes the recording epoch when available and a `transitions` array. Each entry contains the time in microseconds, zero-based log row, subtree instance, node name and registration ID, node UID, previous and current status, and SQLite annotation when present. Timeline zoom does not change the export.

For new Monitor recordings the JSON header also includes `time_basis`, `recording_duration_usec`, `initial_states` and `final_states`. Both state maps cover the whole tree by UID, regardless of the row filters. Final states are reconstructed from the snapshot and the received events. With clock samples, each exported event carries both `wall_time_usec` and `simulation_time_usec`. The selected clock drives `time_usec` and the duration. The recording epoch always refers to wall time.

**Node profile** reports how long each matching node spent in RUNNING during the selected interval and how many times it entered each recorded status. Running intervals are clipped to the selected time range and recording duration. The tree instance and UID distinguish nodes with identical names. A SQLite transition can have an annotation from the executor, which appears when you hover over its node name.

## Record from a BehaviorTree.CPP 4 executor

Instantiate a logger after creating the tree and keep it alive while the executor ticks the tree.

```cpp
#include <behaviortree_cpp/loggers/bt_file_logger_v2.h>

BT::FileLogger2 recording(tree, "execution.btlog");
tree.tickWhileRunning();
```

For SQLite, enable `BTCPP_SQLITE_LOGGING` when building the executor and use `BT::SqliteLogger` from `behaviortree_cpp/loggers/bt_sqlite_logger.h`. Its third constructor argument appends a new session when it is `true`.

The `ReplayTest` suite exercises both BehaviorTree.CPP 4.11.2 loggers, subtree navigation, variable-speed playback, inclusion and exclusion, filtered JSON export, zoom-window playback, and running-time statistics.
