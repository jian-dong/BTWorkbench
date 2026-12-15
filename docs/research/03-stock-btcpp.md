# Can Workbench use unmodified BehaviorTree.CPP?

This initial experiment predates the [implementation on official 4.11.2](04-official-runtime.md). The shipping debug export uses a single standard hook per target. See the [user guide](../monitor.md) for the current procedure.

**Yes for the standard workflows. A client alone cannot guarantee in-place replacement of every node in an arbitrary running tree.** An executor that can load a prepared debug XML can also bypass a threaded action and cancel a running branch with the stock publisher. The replacement result then belongs to a wrapper with its own UID.

This investigation used the [Groot2 product page](https://www.behaviortree.dev/groot/) (listed release 1.10.0) and the [official integration tutorial](https://www.behaviortree.dev/docs/tutorial-basics/tutorial_11_groot2/) for the comparison. Neither specifies the treatment of active threads, scripts or original UIDs during dummy substitution. No proprietary executable or traffic was inspected. The evidence below concerns public BT.CPP 4.11.1 at [365b2e49](https://github.com/BehaviorTree/BehaviorTree.CPP/tree/365b2e499d34ba1220588188a7aa045158909b0f), protocol 2.

## What needs to change

| Workflow | What stock BT.CPP provides | Boundary |
| --- | --- | --- |
| Graph editor, projects, models, search, split view, XML preview | XML and node model export. The UI is client work. | Groot2 lists v3 and v4 editor compatibility. Workbench targets format 4. A legacy reader and writer would need separate validation. |
| Live tree, status, Blackboard, recording | `Groot2Publisher` provides `T`, `S`, `B`, `r` and `t`. | The executor must create the publisher. Custom values need JSON converters. [The transition queue](https://github.com/BehaviorTree/BehaviorTree.CPP/blob/365b2e499d34ba1220588188a7aa045158909b0f/src/loggers/groot2_publisher.cpp#L229-L253) holds 1,000 records. Slow polling can lose older events. |
| Replay, filters, speed and profiling | [FileLogger2](https://github.com/BehaviorTree/BehaviorTree.CPP/blob/365b2e499d34ba1220588188a7aa045158909b0f/src/loggers/bt_file_logger_v2.cpp) and [SQLite](https://github.com/BehaviorTree/BehaviorTree.CPP/blob/365b2e499d34ba1220588188a7aa045158909b0f/src/loggers/bt_sqlite_logger.cpp) contain timestamped transitions keyed by UID. | Calculate durations and counts in the client. See [existing replay evidence](02-runtime-and-regressions.md). |
| Breakpoints, fault injection and simple dummy results | [Protocol 2](https://github.com/BehaviorTree/BehaviorTree.CPP/blob/365b2e499d34ba1220588188a7aa045158909b0f/include/behaviortree_cpp/loggers/groot2_protocol.h#L206-L249) defines `BREAKPOINT=0` and `REPLACE=1` for PRE and POST. | [The publisher](https://github.com/BehaviorTree/BehaviorTree.CPP/blob/365b2e499d34ba1220588188a7aa045158909b0f/src/loggers/groot2_publisher.cpp#L678-L715) installs callbacks. A hook appearing in the dump only confirms installation. |
| Mocking when building a tree | [Factory substitution rules](https://www.behaviortree.dev/docs/tutorial-advanced/tutorial_15_replace_rules/) can select a test node or another registered builder. | [Instantiation](https://github.com/BehaviorTree/BehaviorTree.CPP/blob/365b2e499d34ba1220588188a7aa045158909b0f/src/bt_factory.cpp#L309-L424) consumes the rule. Existing nodes keep their implementation. |

## Loopback observations

The [standalone probe](stock_publisher_probe.cpp) runs a real publisher and a ZeroMQ client on `127.0.0.1`. Every REPLACE request was checked against `HOOKS_DUMP` before ticking. All requests to change execution were confined to these fixtures.

| Requested operation | Observed outcome |
| --- | --- |
| PRE failure on a synchronous action | Returned FAILURE with zero action calls. The XML `_post` script still wrote to the Blackboard once. The one-node status reply was 3 bytes. Recording returned 18 bytes for FAILURE and IDLE. |
| Same hook with a true `_successIf` | Returned SUCCESS with zero calls. The precondition took priority. |
| POST failure on that action | Returned FAILURE after one real action call. |
| Interactive PRE breakpoint | Received the node UID, confirmed the tick was pending, then unlocked with FAILURE. Zero calls until the next normal tick, which succeeded. |
| PRE and POST failure on a `ThreadedAction`, tested separately | Each returned SUCCESS and ran the worker once. |
| PRE failure on the running parent `Sequence` | Returned FAILURE while the worker remained RUNNING. Cancellation count was zero until explicit fixture cleanup. |
| Add a factory rule after constructing a tree | The original worker ran successfully. A second tree built with the rule returned FAILURE with no additional worker call. |

[TreeNode::executeTick](https://github.com/BehaviorTree/BehaviorTree.CPP/blob/365b2e499d34ba1220588188a7aa045158909b0f/src/tree_node.cpp#L71-L157) checks preconditions before the PRE callback. A terminal PRE result skips `tick()` and can still trigger completion scripts. POST runs after the scripts. [ThreadedAction::executeTick](https://github.com/BehaviorTree/BehaviorTree.CPP/blob/365b2e499d34ba1220588188a7aa045158909b0f/src/action_node.cpp#L210-L290) has its own dispatch path that bypasses both callbacks. This is a concrete counterexample to universal replacement through standard hooks.

## A working alternative using only stock control nodes

Load the following structure **before instantiation** in a separate debug XML. The example preserves the original child order and the output remapping inside the selected branch. The probe supplies the `Job` definition with a cooperative threaded worker.

```xml
<WhileDoElse>
  <AlwaysSuccess name="gate"/>
  <Sequence>
    <SubTree ID="Job" name="job" output="{value}"/>
  </Sequence>
  <AlwaysFailure name="result"/>
</WhileDoElse>
```

1. With no hooks the first child succeeds and the second child runs.
2. Set **POST → Replace result → Failure** on `gate`. Use POST because PRE can be skipped when the gate is already in SUCCESS. On the next visit [WhileDoElse](https://github.com/BehaviorTree/BehaviorTree.CPP/blob/365b2e499d34ba1220588188a7aa045158909b0f/src/controls/while_do_else_node.cpp#L30-L82) calls [haltChild](https://github.com/BehaviorTree/BehaviorTree.CPP/blob/365b2e499d34ba1220588188a7aa045158909b0f/src/control_node.cpp#L55-L63) on the second child and runs the third.
3. To return success instead, set **PRE → Replace result → Success** on `result`. To restore normal execution, remove the gate hook and clear any remaining result hook.

In the probe, one-shot gating before start produced FAILURE with zero worker calls. Switching away from an active branch produced one cancellation and left the worker IDLE. A one-shot SUCCESS on the result node was followed by FAILURE. Neither bypass ran the original completion script or wrote the output. Removing the gate restored execution, with call number 2 remapped to `value` and one completion script write.

**Trade-offs.** The wrapper adds three nodes per prepared location. It changes runtime UIDs, transitions and possibly generated paths. Record the mapping per subtree instance and distinguish real transitions from simulated results in monitoring and replay. The original node does not emit the wrapper's terminal status. Cancellation requires a subsequent visit and a cooperative halt. Halt scripts may run and earlier effects remain. The two hook changes are separate operations. No guarantee was tested for concurrent edits, connection loss, arbitrary custom nodes or timing equivalence.

## Historical build at Workbench commit `e947330a`

At that revision a monitoring build patched a private source copy, added hook mode 2 and advertised `BTCPP_dummy_hook="1"`. The client referenced the extended enum. The current implementation removed those changes and the patch file.

## Patched client with a stock executor

On 2026-12-15 a second experiment ran Workbench's actual `MonitorSession` in a Qt 6.8.4 console harness and a stock 4.11.1 publisher in a separate process on `127.0.0.1:48370` and port 48371. Only the client linked a patched library. The child had its own `$ORIGIN/lib` search path and inherited no `LD_LIBRARY_PATH`. Both libraries came from the same upstream commit. The client used the repository's unmodified session, runtime tree parser, XML utilities, editor data types and log codec.

The session negotiated protocol 2 and version 4.11, found UID 1, received status and Blackboard updates, and rejected a DUMMY request locally. A normal tick ran the action once. Both a PRE replacement and an interactive PRE breakpoint resumed with FAILURE left the action count at one. Workbench saved seven transitions for UID 1. The first tick after graceful disconnect succeeded and raised the count to two. The recording's XML had no `BTCPP_dummy_hook` attribute. This exercises session behavior and the transport. The [UI capability check](../../bt_editor/sidepanel_monitor.cpp#L245-L257) was reviewed in source. This run did not test the full GUI or other runtime versions.

The historical harness applied the patch from Workbench commit `e947330a` in a second source copy, the CMake settings below with `-S patched -B clientlib`, and `cmake --build clientlib --parallel 8`. The standalone publisher used the stock probe's compiler flags. The client used Qt's `moc` on `monitor_session.h`, Clang 18 and `-Lclientlib -lbehaviortree_cpp`. Library selection was checked with `ldd ./client` and `env -u LD_LIBRARY_PATH ldd ./publisher` before `timeout 15s ./client`. The harnesses, captures and logs were kept outside the repository.

| Artifact | SHA-256 |
| --- | --- |
| Client library | `4866e119d62391717beb01160ce52a4d931fae31c91dbb9b5c32af180119d273` |
| Qt client harness | `85463c764581d9c9b3495fcd4bd2873e9eb3136465150c0d599f6b33bfcedd52` |
| Stock publisher harness | `4bcdc18e0ee543b5481fdf459855d4d521788c18a6347ca558bc9eb49a356d7b` |
| Recorded log | `1c977c85c6d35668ed3e75cfb243b9f752a351e4300786a14ffa3c37c5711b31` |

REA 7.1.0 `inspect_native_exports` and the same `inspect_analysis_view` filter below found the three extra symbols in the client library, including `setTickReplacementFunction` at 0x107630 (parent `ev_a7e972d1ca65e481d0ca5016e45b34697a364c6a13d9afc857d15d201a03f05a`, page `ev_507edc49af5c9c0b1c589e93c0d003a65f321283930ecedc355f8c9c28376fdc`). `capture_process_scenario(executable=…/client, filesystem_observation_paths=[…/mixed.btlog], timeout_ms=15000)` recorded exit 0, untruncated output and an 8,011-byte log (`ev_41cb35e73fa3195565b6a02818da8fe4f0b6cfc517cd6ae8970a840d1e5e1074`). The capture observes process output and the log file. It does not trace individual packets. `reset_investigation(save_path=…/mixed-rea.json)` saved the evidence separately.

## Reproduction and REA evidence

Run from Workbench with the public checkout at `../BehaviorTree.CPP`. This uses a scratch directory because upstream CMake writes a `.clangd` file. The experiment ran on 2026-12-15 on Ubuntu 20.04 x86-64 with Clang 18.1.8, CMake 4.5.0, libzmq 4.3.2 and SQLite 3.31.1. Leave loopback ports 48360 through 48369 free.

```sh
set -eu
work=$(mktemp -d)
mkdir "$work/stock"
git -C ../BehaviorTree.CPP archive 365b2e499d34ba1220588188a7aa045158909b0f | tar -xC "$work/stock"
cp docs/research/stock_publisher_probe.cpp "$work/probe.cpp"
cd "$work"
cmake -S stock -B lib -G Ninja -DCMAKE_CXX_COMPILER=/usr/bin/clang++-18 \
  -DCMAKE_C_COMPILER=/usr/bin/clang-18 -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_FLAGS_RELEASE="-O1 -DNDEBUG" -DBUILD_TESTING=OFF \
  -DBTCPP_BUILD_TOOLS=OFF -DBTCPP_EXAMPLES=OFF -DBTCPP_SHARED_LIBS=ON \
  -DBTCPP_GROOT_INTERFACE=ON -DBTCPP_SQLITE_LOGGING=ON
cmake --build lib --parallel 8
clang++-18 -std=c++17 -Wall -Wextra -Istock/include -Ilib/generated \
  -Istock/3rdparty/cppzmq probe.cpp -Llib -Wl,-rpath,'$ORIGIN/lib' \
  -lbehaviortree_cpp -lzmq -pthread -o probe
sha256sum lib/libbehaviortree_cpp.so probe probe.cpp
ldd ./probe
timeout 15s ./probe
```

| Artifact | SHA-256 |
| --- | --- |
| Stock shared library | `507cc0a125514b05b08fe1b4bcc0a1883d43e5c7f2e8a79b51d93a640dfd824a` |
| Probe executable | `6fe85d2ff6ab7077fff994aaf39a169957c95b636cf6051f76bbc52366ffaa66` |
| Probe source | `767b793fee22a0c5635d84f0521152e697e8e013e025883f62ee69e8056400ec` |

REA 7.1.0 MCP operations used absolute paths in the scratch directory.

| Operation | Result and evidence ID |
| --- | --- |
| `inspect_native_exports(path=…/lib/libbehaviortree_cpp.so, detail=summary)` | 3,087 exports, complete dynamic symbol coverage. Parent `ev_7d928378573964c41690a4976ae80e0d28b7f52f3b9373c70c4a3a6b1679450e` |
| `inspect_analysis_view(kind=native-exports, collection=exports, name_prefixes=…, limit=16)` | 12 matches including `TreeNode::executeTick` at 0x105800, `ThreadedAction::executeTick` at 0x93970, `Groot2Publisher::insertHook` at 0x1452f0 and `WhileDoElseNode::tick` at 0x13c2b0. Page `ev_b0fc838f8b9ae674a33708d0a83cc63410dc86807208708ba5ca066de21ddb64` |
| `inspect_elf_dependencies(path=…/probe, detail=summary)` and `inspect_analysis_view(kind=elf-dependencies, collection=needed, limit=10)` | Seven dependencies including `libbehaviortree_cpp.so` and `libzmq.so.5`. RUNPATH was `$ORIGIN/lib`. Parent `ev_d657d4c9deb4a8496643fa014b0e1942732b9af8ec8084021ebc72a0a100b520`, page `ev_68cdf2beddcb85f47eaef2ba0adef996ac4ad61c25b4b8ec843044c10389070a` |
| `capture_process_scenario(executable=…/probe, working_directory=…, timeout_ms=15000, idle_timeout_ms=15000)` | Exit 0, untruncated terminal observations, verified process group cleanup. `ev_908dca5a951b8ce71c8958fa49bdfe981f98a65c3ee6a6892e031ce266935225`. Ten additional direct runs produced identical output. |

The symbol filter used the mangled prefixes for the four functions above, both tick callback setters, `unlockBreakpoint`, `addSubstitutionRule`, `haltChild`, `WriteTreeToXML`, both logger constructors, and the patch's `setTickReplacementFunction` and two `executeTickImpl` methods. Those three extension symbols had no matching dynamic exports. ELF symbols alone cannot establish call paths. The source and the probe establish the behavioral distinction. A pre-existing library from a different host was inspected statically only and excluded from the runs because its ABI and ROS dependencies were unavailable.

`ldd` resolved the library to the scratch build. The process capture records the executable digest and terminal results. It does not trace packets or record loaded library bytes. `reset_investigation(save_path=…/stock-btcpp-rea.json)` saved the evidence bundle outside the repository. REA is only used for research.
