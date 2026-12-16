# Monitor and debug a live tree

**Use the latest official BehaviorTree.CPP release, currently 4.11.2.** Workbench and your executor use unmodified upstream code. Keep your own node registrations and original XML for monitoring, Blackboard inspection, recording, breakpoints and ordinary replacements. To bypass a threaded action or cancel a running branch, load the [debug XML copy](#run-a-node-as-a-dummy).

Keep a BehaviorTree.CPP publisher alive while your application ticks the tree. For example, with BehaviorTree.CPP 4.11.2 and `BTCPP_GROOT_INTERFACE` enabled, create a publisher with a loopback listener.

```cpp
#include <behaviortree_cpp/loggers/groot2_publisher.h>

BT::Groot2Publisher publisher(tree, 1667, "127.0.0.1");
// Tick the tree in the executor while the publisher is alive.
```

In Workbench choose **Monitor**, enter the host and server port, then choose **Connect**. Workbench uses the server port for requests and the following port for notifications. Status changes appear on the canvas as the executor ticks. The **History** tab shows the latest 200 changes observed in status polls. Select a row to locate its node. Use recording when you need the execution transition log. Each runtime subtree instance has a separate tab, even when several instances share a definition.

Select **Blackboard**, then pick an instance to see its exported values. Expand arrays to see entries by index and expand objects to see their fields. Publishers that expose an external global Blackboard display it under **ROOT**. Custom C++ types need a JSON converter in the executor to appear.

Use **Debug** to find the runtime node by name, tree, or UID. A pre-tick breakpoint pauses before the node runs. A post-tick breakpoint pauses after it runs. Select **Continue** to run the pre-tick node or keep the post-tick result. Select **Success** or **Failure** to supply that result immediately. Clear **Zoom to breakpoint on hit** to keep the canvas view in place when a breakpoint pauses. Workbench remembers this preference.

Use **Replace result** to return a selected status on each hit. A pre-tick replacement skips the original tick on nodes that execute the publisher's callbacks, including synchronous and stateful actions, conditions, control nodes, decorators, and subtree nodes in the reference runtime. Preconditions can decide the result before a pre-tick hook, and postconditions may still run. The official `BT::ThreadedAction` implementation bypasses these debugger callbacks. Choose **Remove after one hit** for a one-time hook. [BehaviorTree.CPP callback implementation](https://github.com/BehaviorTree/BehaviorTree.CPP/blob/4a4d1ca18c2fba690e950ec2ef0a883c49162346/src/tree_node.cpp) · [Threaded action implementation](https://github.com/BehaviorTree/BehaviorTree.CPP/blob/4a4d1ca18c2fba690e950ec2ef0a883c49162346/src/action_node.cpp)

## Run a node as a dummy

1. Open the source XML or project in Editor and choose **File → Export Debug XML…**. Pick a separate file. This exports the combined editor snapshot and leaves the project, includes, unsaved edits and normal save target intact.
2. Load that copy through the executor's regular tree-loading path, for example `factory.createTreeFromFile("./main.debug.xml")`. Create the official publisher on the new tree. Reconnect Workbench if needed.
3. Select the original runtime node in **Debug**. Choose **Run as dummy**, **Success** or **Failure**, then **Set hook**. The option appears only on recognized targets in a prepared tree. Connecting or selecting a node alone leaves execution unchanged.
4. Use **Remove after one hit** for one visit. For a persistent rule, choose **Remove** to restore normal execution or before selecting the opposite outcome. Graceful disconnect removes hooks installed by this session.

The same export is available from the command line.

```sh
bt-workbench ./main.xml --output-debug-xml ./main.debug.xml
```

Each source node gains five built-in helpers with names beginning `__btw_v1_`. The exporter rejects a reserved name, repeated preparation, an expanded tree over 65,535 UIDs or nesting beyond the runtime's limit of 256. A debug tree uses more memory and produces more transitions. Generated paths, UIDs and timing can change. Select the original node by name or subtree instance. The graph and recorded log include the helpers that return the simulated result.

A single official POST replacement on a helper changes the branch on its next visit. The bypassed node's normal tick, scripts and output writes are skipped. If work is running, normal halt cleanup and halt scripts can run. Cancellation requires a cooperative action. A command cannot undo prior effects or interrupt a blocked tick. Load the original XML again when finished debugging. [Implementation and live verification](research/04-official-runtime.md)

## Hook presets and recording

Use **Save hooks…** to export the current executor's hooks to a `.bthooks` file. After connecting to an executor with the same tree structure, choose **Load hooks…** to apply that file. Workbench resolves saved node locations to the connected executor's UIDs. It checks the complete configuration before applying it and rejects a different tree, unknown protocol modes, invalid hook phases, and conflicting changes to paused or externally installed hooks.

Choose **Start recording…**, select a destination, and leave the executor running while Workbench collects transitions. Choose **Stop recording** to finish the `.btlog` file, then open it in [Replay](replay.md). Disconnect through Workbench or close its window to finish an active recording and remove hooks installed by the current connection. If the connection drops, Workbench saves the batches it already received. The publisher has a heartbeat timeout for debugger hooks when contact is lost.

Monitor requests a status snapshot just before starting the recording. The snapshot and elapsed time are stored in the XML header. A node already running at the start contributes to its running duration, even if it stays active for the whole recording. The original transition records and row numbers stay intact.

The publisher handles snapshot and start as two requests. A transition in the short gap can escape both. Recording duration uses the local monotonic time between sending start and stop, extended to the final event if necessary. Network latency can affect the endpoints. After an unexpected disconnect only previously received batches are available.

### Optional ROS 2 simulation time

Start Workbench from a shell with ROS 2 sourced and Python 3, `rclpy` and `rosgraph_msgs` available. Connect to the executor, select **ROS 2 /clock** and wait for the first clock message to enable recording. For a namespaced topic, set `BT_WORKBENCH_CLOCK_TOPIC` before launch. Clear the checkbox to record wall time alone.

Keep the resulting `run.btlog` and `run.btlog.clock.csv` together. [Replay](replay.md) offers the second time axis when the samples cover the recording. Sample times come from the Workbench host and are matched to the publisher epoch. Use synchronized host clocks, ideally on the same machine. The sampling interval is about 5–10 ms and message delivery adds uncertainty. Interruptions in clock delivery look like a pause. Start a new recording after a simulation time reset.

### Publisher compatibility

Monitor uses the protocol and capabilities of the pinned BehaviorTree.CPP 4.11.2 source. The publisher reports the protocol ID and the `BTCPP_version` attribute. Workbench checks protocol 2 and the reported major and minor version `4.11`. These fields cannot establish which patch release or binary the executor loaded. Pin the official release in the executor build as well.

```sh
bt-workbench --mode monitor --address localhost --server_port 1667 --autoconnect
```

The publisher accepts debugging commands from clients that can reach its port. Use a listener and network appropriate for the executor you are testing.
