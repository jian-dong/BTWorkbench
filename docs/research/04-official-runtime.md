# Official BehaviorTree.CPP 4.11.2 verification

On 2026-12-15 the highest stable tag and upstream HEAD both resolved to [4.11.2 at 4a4d1ca1](https://github.com/BehaviorTree/BehaviorTree.CPP/commit/4a4d1ca18c2fba690e950ec2ef0a883c49162346). The [upstream build definition](https://github.com/BehaviorTree/BehaviorTree.CPP/blob/4.11.2/CMakeLists.txt) and [changelog](https://github.com/BehaviorTree/BehaviorTree.CPP/blob/4.11.2/CHANGELOG.rst) identify the release. This supersedes the [earlier experiment](03-stock-btcpp.md).

## Build and source checks

The supported build uses one upstream revision. The digest covers `CMakeLists.txt` and the files under `src`, `include`, `cmake` and `3rdparty`. The checked source is the one passed to CMake's `add_subdirectory`. The optional local checkout is copied to protect it from upstream's generated `.clangd`. The CI check compares the fetched revision with the latest numeric release tag. A new release requires updating the pin and digest together and rerunning the suite.

```sh
git ls-remote https://github.com/BehaviorTree/BehaviorTree.CPP.git HEAD 'refs/tags/4.*'
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 10
git -C build/_deps/btcpp-src rev-parse HEAD
git -C build/_deps/btcpp-src diff --exit-code HEAD --
(cd build/_deps/btcpp-src && find 3rdparty src include cmake CMakeLists.txt -type f |
  LC_ALL=C sort | xargs sha256sum | sha256sum)
QT_QPA_PLATFORM=offscreen ./build/test/workbench_tests
QT_QPA_PLATFORM=offscreen ./build/test/workbench_tests --gtest_shuffle --gtest_random_seed=4112
```

The input digest was `0dc6874fd7e42c7c0c3700b8f31b7be73c55d8a5ad9c16f0a0726087cfb4c52b`. The tracked upstream tree was clean. A 4.11.1 source copy and a scratch copy of 4.11.2 with a comment appended to `groot2_protocol.h` both failed configuration. The monitor-disabled build used a separate official checkout via `-DGROOT_BTCPP_SOURCE_DIR=...` and `-DGROOT_ENABLE_MONITOR=OFF`.

The Linux x86-64 host used Clang 18, CMake, Ninja, Qt 6.8.4 and the local Qt and cppzmq package prefixes. Local flags included `-O1 -DNDEBUG` and library search paths for the packaged Qt dependencies. The commands above use normal system search paths. All 75 tests passed twice, including the shuffled run. The monitor-disabled build passed 45 tests.

## Execution path

The [official protocol](https://github.com/BehaviorTree/BehaviorTree.CPP/blob/4.11.2/include/behaviortree_cpp/loggers/groot2_protocol.h) defines BREAKPOINT and REPLACE. [ThreadedAction](https://github.com/BehaviorTree/BehaviorTree.CPP/blob/4.11.2/src/action_node.cpp) has its own execution path. It does not run the standard debugger callbacks. The editor can prepare each node using the following structure, shown without helper names.

```xml
<WhileDoElse>
  <AlwaysSuccess/>
  <WhileDoElse>
    <AlwaysSuccess/>
    <OriginalNode/>
  </WhileDoElse>
  <AlwaysSuccess/>
</WhileDoElse>
```

With no command both gates succeed and the original node runs. A simulated success forces the outer gate to return FAILURE and selects the final success leaf. A simulated failure forces the inner gate to return FAILURE. The two-child control resets its children and returns failure. Only one POST REPLACE hook is required. POST works on repeated visits while a gate still has SUCCESS from the last visit. See [WhileDoElse](https://github.com/BehaviorTree/BehaviorTree.CPP/blob/4.11.2/src/controls/while_do_else_node.cpp) and [ControlNode cleanup](https://github.com/BehaviorTree/BehaviorTree.CPP/blob/4.11.2/src/control_node.cpp).

The [XML parser](https://github.com/BehaviorTree/BehaviorTree.CPP/blob/4.11.2/src/xml_parsing.cpp) counts nested subtree calls toward its depth limit. The export tests cover 63 and 64 successive prepared subtree calls and repeated instances that would exhaust the [16-bit UID allocator](https://github.com/BehaviorTree/BehaviorTree.CPP/blob/4.11.2/src/bt_factory.cpp). Tests also check the original XML, included files, execution order, scripts and remapped ports.

## Separate executor process

A scratch executor registered a `BT::ThreadedAction` named `Count` that increments `Blackboard.calls` and returns SUCCESS. Its input was a single-node Main tree with `<Count name="Actual"/>` and a matching Action model. Workbench exported the debug copy. The executor loaded `./input.debug.xml` with the official factory, bound `BT::Groot2Publisher` to loopback ports 48370 and 48371 and called `tickWhileRunning()` for each requested tick. Its only BT.CPP dependency was the shared library built separately from the official Git archive. The temporary Qt harness used the current Workbench `MonitorSession` and launched the executor in a child process.

```sh
export QT_QPA_PLATFORM=offscreen
./build/bt-workbench "$work/input.xml" --output-debug-xml "$work/input.debug.xml"
mkdir -p "$work/stock"
git -C build/_deps/btcpp-src archive 4.11.2 | tar -xC "$work/stock"
cd "$work"
cmake -S stock -B lib -G Ninja -DCMAKE_CXX_COMPILER=/usr/bin/clang++-18 \
  -DCMAKE_C_COMPILER=/usr/bin/clang-18 -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_FLAGS_RELEASE="-O1 -DNDEBUG" -DBUILD_TESTING=OFF \
  -DBTCPP_BUILD_TOOLS=OFF -DBTCPP_EXAMPLES=OFF -DBTCPP_SHARED_LIBS=ON \
  -DBTCPP_GROOT_INTERFACE=ON -DBTCPP_SQLITE_LOGGING=ON
cmake --build lib --parallel 8
clang++-18 -std=c++17 -Istock/include -Ilib/generated -Istock/3rdparty/cppzmq \
  publisher.cpp -Llib -Wl,-rpath,'$ORIGIN/lib' -lbehaviortree_cpp -lzmq -pthread -o publisher
ldd ./publisher
./client
```

Both processes reported 4.11.2. The session identified the original action at UID 5, read the Blackboard, and recorded and decoded 43 transitions across the first four ticks. The fifth tick followed graceful disconnect.

| Action | Tree result | Total real worker calls |
| --- | --- | --- |
| Observe only | SUCCESS | 1 |
| Simulate failure | FAILURE | 1 |
| Remove rule | SUCCESS | 2 |
| Simulate success | SUCCESS | 2 |
| Disconnect | SUCCESS | 3 |

The temporary harness, binaries, logs and REA bundle remain outside the repository. The checked-in GoogleTest cases exercise the same behavior with loopback publishers and additionally check cancellation of a running worker and its parent.

## REA 7.1.0 evidence

The REA MCP calls below used absolute paths to the named binaries. For both ELF images the retained view used the parent evidence ID from the summary. The test capture set `QT_QPA_PLATFORM=offscreen` and used the installed Qt plugin directory. The working directories were the source root for tests and the scratch directory for the separate process check.

```text
inspect_elf_dependencies(path=<binary>, detail="summary")
inspect_analysis_view(source={kind:"retained-evidence", evidence_id:<parent>},
                      view={kind:"elf-dependencies", collection:"needed", limit:32})
capture_process_scenario(executable=<build/test/workbench_tests>, timeout_ms=30000,
  arguments=["--gtest_filter=BtCpp4Test.debug*:WorkspaceTest.multiFileEditor:MonitorTest.dummy*:MonitorTest.hookConfigurationRoundTrip:MonitorSessionTest.observesWithoutChangingExecution:Monitor/*"])
capture_process_scenario(executable=<client>, timeout_ms=15000)
reset_investigation(save_path=<scratch>/official-4112-evidence.json)
```

| Verified item | SHA-256 |
| --- | --- |
| Workbench | `e987f9f537124744cf9cce874f821ce34746a5f8f6bfe8fb967f3788590108e9` |
| Workbench tests | `da90d5665bd8c29f30b4fd2b12e852955207d614fda4af33d2fbf6a1b5ce5785` |
| Separate official library | `f07d06d8cbc0ec0b7e684be37a097b8e304c3c85f9ce48b3acd38b0a5f91e471` |
| Executor | `241f9ecca509d4e06546697e3818affaf42100b72a12d4d337ac7f1a75c576f9` |
| Session harness | `7ddfe895dc2b7c27d7ca591d1f4a867ff77775fa0b1a4ebc46486f20d94e06e9` |
| Exported debug XML | `0cc7d96c67cf563cc083b748ee5f0356dfb2aeda1a6fdcdbf6609436ae3b079a` |
| Saved evidence bundle | `e2c5db27b9e1abd8d6e78b5f88715333e5a52cff7ec154d534356f0dc6c6a5ef` |

Workbench's ELF dependencies included Qt 6, SQLite and ZeroMQ. BT.CPP was linked statically. The executor listed `libbehaviortree_cpp.so`, `libzmq.so.5` and system libraries. Neither required REA. The loader resolved the executor's library to the scratch build. Both captures exited with code 0 without output truncation. The filtered run passed 19 cases.

ELF dependency names alone cannot establish source identity. The digest check covers the Workbench build inputs. Protocol 2 reports only `4.11` and cannot attest a remote binary's origin or patch level. An arbitrary existing executor still needs to load the debug copy to bypass threaded actions. Additional controls change UIDs, timing and recorded transitions. Cancellation takes effect at the next visit and depends on cooperative halt behavior. These tests do not establish equivalence to undocumented Groot2 behavior.
