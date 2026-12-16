# Recording and replay verification

On 2026-12-16 the Workbench changes based on `9f8b1c0` were tested on Ubuntu 24.04 x86-64 with GCC 13.3, Qt 6.4.2, CMake 3.28.3 and Ninja. Workbench and the separate test executor used the unmodified official BehaviorTree.CPP 4.11.2 source at `4a4d1ca18c2fba690e950ec2ef0a883c49162346`. The Workbench CMake check verified its pinned source digest. The test executor used a local FetchContent override for that same source.

## Reproduction

Set `SRC` to the official source directory. Use a configured Qt 6 installation or set `CMAKE_PREFIX_PATH` to its prefix. Run from the Workbench root.

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DGROOT_BTCPP_SOURCE_DIR="$SRC" -DGROOT_ENABLE_MONITOR=ON -DBUILD_TESTING=ON
cmake --build build --parallel 10
QT_QPA_PLATFORM=offscreen ./build/test/workbench_tests
QT_QPA_PLATFORM=offscreen ./build/test/workbench_tests --gtest_shuffle --gtest_random_seed=4112
cmake -S . -B build-no-monitor -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DGROOT_BTCPP_SOURCE_DIR="$SRC" -DGROOT_ENABLE_MONITOR=OFF -DBUILD_TESTING=ON
cmake --build build-no-monitor --parallel 8
QT_QPA_PLATFORM=offscreen ./build-no-monitor/test/workbench_tests
```

Both monitor-enabled runs passed all 83 tests. The monitor-disabled build passed all 49. The loopback tests include an upstream publisher with a running Sleep node and a scripted publisher with a known state at the recording boundary. Tests also cover IDLE encoded with the previous outcome, clock resets and malformed metadata, snapshot seeking when several events share time zero, quiet windows, action filtering, bar navigation and JSON export.

## Demo integration

An offscreen Qt harness drove the Monitor and Replay widgets against the Atom MuJoCo simulation and a separate inference process over loopback. ROS 2 Kilted used an isolated domain and topic namespace. The harness compared the FileLogger2 header, XML UIDs and nine-byte events with exported JSON and sought forward and backward across each row. Local captures and the demo-specific harness remain outside the source tree.

| Scenario | Observed result |
| --- | --- |
| Start before the first tick and stop normally | 39 nodes, 360 transitions and 13 action starts. All 720 forward and reverse seeks matched. |
| Attach during walk and disconnect through Monitor | 139 events. UID 21 first left RUNNING for IDLE at 661,668 µs. Its profile includes that first interval. |
| Keep walk running for the whole recording | Zero transitions. The recorded duration and walk running time were both 797,554 µs. Playback stopped after about 798 ms. |
| Sample ROS 2 time at 2× and pause for about 600 ms | 193 events. The 1.5 s preparation phase took 0.750072 s of wall time and 1.504 s of sampled simulation time. The complete log spanned 5.797271 s wall time and 10.382 s simulation time. |
| Replay a pre-change Monitor file | The 360 events passed 720 seeks. The parsed JSON matched the earlier export exactly. |

The [upstream publisher](https://github.com/BehaviorTree/BehaviorTree.CPP/blob/4a4d1ca18c2fba690e950ec2ef0a883c49162346/src/loggers/groot2_publisher.cpp) processes STATUS and recording start separately. Transitions in that gap can escape both observations. The stop reply has no timestamp. Workbench estimates duration with its monotonic clock and retains at least the last event time. The final state is reconstructed from the received transitions. Lost publisher batches can affect that result. ROS 2 times are sampled locally and depend on clock synchronization and delivery latency.

## Binary checks

For each local binary, the REA calls were `inspect_elf_dependencies(path=<absolute path>, detail="summary")` followed by `inspect_analysis_view(source={kind:"retained-evidence", evidence_id:<parent_evidence_id>}, view={kind:"elf-dependencies", collection:"needed", limit:32})`.

| Binary | SHA-256 | Retained evidence |
| --- | --- | --- |
| `bt-workbench` | `57548c90cb71baba6061e049fa0d71ea03be43849582a3be6662b92691d3fd1d` | `ev_899e2a27b188e0dfbda28b41e12368ded3fb9374344b66a9addcafdad55688c1` |
| Demo `inference_node` | `c62c1c73044e24ac9f45f5f490cb46056a08c8e5983380c98d06f871456cd516` | `ev_490bf0bc24eb791f10a4233b86bbbb90fe2fbbe27ffc537f121f323cdb34ff97` |

The Workbench ELF lists 12 direct dependencies, including Qt 6, ZeroMQ and SQLite. Python, ROS and REA are absent from this list. The executor lists 26, including ROS 2, TinyXML2 and ZeroMQ. ELF dependency records cannot identify static source revisions, optional subprocesses or behavior at runtime. The build inputs and loopback tests provide those checks separately.
