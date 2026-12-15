// Standalone research probe. Run in a scratch directory against stock BT.CPP.
#include <behaviortree_cpp/bt_factory.h>
#include <behaviortree_cpp/loggers/groot2_publisher.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <future>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <zmq_addon.hpp>

using namespace std::chrono_literals;
namespace M = BT::Monitor;
using Status = BT::NodeStatus;
using Phase = M::Hook::Position;
using Json = nlohmann::json;

void check(bool ok, const char* message) {
  if (!ok) throw std::runtime_error(message);
}

struct Link {
  BT::Groot2Publisher publisher;
  zmq::context_t context;
  zmq::socket_t socket{context, ZMQ_REQ};

  Link(BT::Tree& tree, unsigned port) : publisher(tree, port, "127.0.0.1") {
    socket.set(zmq::sockopt::linger, 0);
    socket.set(zmq::sockopt::rcvtimeo, 1500);
    socket.set(zmq::sockopt::sndtimeo, 1500);
    socket.connect("tcp://127.0.0.1:" + std::to_string(port));
    auto xml = request(M::FULLTREE);
    check(xml.find("BTCPP_version=\"4.11\"") != std::string::npos &&
              xml.find("BTCPP_dummy_hook") == std::string::npos,
          "unexpected publisher");
  }

  std::string request(M::RequestType type, std::string body = {}) {
    M::RequestHeader header(type);
    zmq::multipart_t out, in;
    out.addstr(M::SerializeHeader(header));
    if (!body.empty()) out.addstr(body);
    check(out.send(socket) && in.recv(socket) && !in.empty(),
          "request timeout");
    if (in[0].to_string() == "error" && in.size() == 2)
      throw std::runtime_error(in[1].to_string());
    check(in[0].size() == M::ReplyHeader::size(), "bad header");
    auto reply = M::DeserializeReplyHeader(in[0].to_string());
    check(reply.request == header && reply.request.protocol == M::kProtocolID,
          "wrong reply");
    return in.size() == 2 ? in[1].to_string() : "";
  }

  void replace(uint16_t uid, Phase phase, Status result = Status::FAILURE,
               bool once = false) {
    M::Hook hook;
    hook.node_uid = uid;
    hook.mode = M::Hook::Mode::REPLACE;
    hook.position = phase;
    hook.desired_status = result;
    hook.remove_when_done = once;
    const Json command = hook;
    request(M::HOOK_INSERT, command.dump());
    const auto installed = Json::parse(request(M::HOOKS_DUMP));
    check(std::find(installed.begin(), installed.end(), command) !=
              installed.end(),
          "missing hook");
  }

  void remove(uint16_t uid, Phase phase) {
    request(M::HOOK_REMOVE,
            Json{{"uid", uid}, {"position", int(phase)}}.dump());
  }
};

struct Counts {
  std::atomic<int> calls{0}, cancelled{0};
  std::atomic<bool> hold{false};
};

struct Worker : BT::ThreadedAction {
  Counts& counts;
  Worker(const std::string& name, const BT::NodeConfig& config,
         Counts* counters)
      : ThreadedAction(name, config), counts(*counters) {}
  static BT::PortsList providedPorts() { return {BT::OutputPort<int>("out")}; }
  Status tick() override {
    int number = ++counts.calls;
    while (counts.hold && !isHaltRequested()) std::this_thread::sleep_for(1ms);
    if (isHaltRequested()) {
      ++counts.cancelled;
    } else {
      check(bool(setOutput("out", number)), "worker output");
    }
    return Status::SUCCESS;
  }
};

void synchronous() {
  int calls = 0;
  BT::BehaviorTreeFactory factory;
  factory.registerSimpleAction("Count", [&](BT::TreeNode&) {
    ++calls;
    return Status::SUCCESS;
  });
  auto tree = factory.createTreeFromText(R"(
    <root BTCPP_format="4"><BehaviorTree ID="Main">
      <Count _successIf="bypass" _post="writes = writes + 1"/>
    </BehaviorTree></root>)");
  auto bb = tree.rootBlackboard();
  bb->set("bypass", false);
  bb->set("writes", 0);
  Link link(tree, 48360);
  const auto uid = tree.rootNode()->UID();
  link.request(M::TOGGLE_RECORDING, "start");
  link.replace(uid, Phase::PRE);
  auto status = tree.tickExactlyOnce();
  auto board = Json::from_msgpack(link.request(M::BLACKBOARD, "Main"));
  auto snapshot = link.request(M::STATUS);
  link.request(M::TOGGLE_RECORDING, "stop");
  auto transitions = link.request(M::GET_TRANSITIONS);
  std::cout << "sync PRE=" << status << " calls=" << calls << " board=" << board
            << " status_bytes=" << snapshot.size()
            << " transition_bytes=" << transitions.size() << '\n';
  check(status == Status::FAILURE && calls == 0 &&
            bb->get<int>("writes") == 1 && board.at("Main").at("writes") == 1 &&
            snapshot.size() == 3 && transitions.size() == 18 &&
            transitions[8] == static_cast<char>(Status::FAILURE) &&
            transitions[17] == static_cast<char>(Status::IDLE),
        "sync PRE");
  bb->set("bypass", true);
  status = tree.tickExactlyOnce();
  std::cout << "sync PRE with _successIf=true: " << status << " calls=" << calls
            << '\n';
  check(status == Status::SUCCESS && calls == 0, "precondition");
  bb->set("bypass", false);
  link.remove(uid, Phase::PRE);
  link.replace(uid, Phase::POST);
  status = tree.tickExactlyOnce();
  std::cout << "sync POST=" << status << " calls=" << calls << '\n';
  check(status == Status::FAILURE && calls == 1, "sync POST");
}

void breakpoint() {
  std::atomic<int> calls{0};
  BT::BehaviorTreeFactory factory;
  factory.registerSimpleAction("Count", [&](BT::TreeNode&) {
    ++calls;
    return Status::SUCCESS;
  });
  auto tree = factory.createTreeFromText(R"(
    <root BTCPP_format="4"><BehaviorTree ID="Main"><Count/></BehaviorTree></root>)");
  Link link(tree, 48368);
  zmq::socket_t sub(link.context, ZMQ_SUB);
  sub.set(zmq::sockopt::subscribe, "");
  sub.set(zmq::sockopt::rcvtimeo, 1500);
  sub.connect("tcp://127.0.0.1:48369");
  // Give the publisher time to process the subscription before its only hit.
  std::this_thread::sleep_for(100ms);
  M::Hook hook;
  hook.node_uid = tree.rootNode()->UID();
  hook.mode = M::Hook::Mode::BREAKPOINT;
  hook.position = Phase::PRE;
  link.request(M::HOOK_INSERT, Json(hook).dump());
  auto tick =
      std::async(std::launch::async, [&] { return tree.tickExactlyOnce(); });
  zmq::multipart_t notification;
  check(notification.recv(sub) && notification.size() == 2 &&
            notification[0].size() == M::RequestHeader::size() &&
            M::DeserializeRequestHeader(notification[0].to_string()).type ==
                M::BREAKPOINT_REACHED &&
            notification[1].to_string() == std::to_string(hook.node_uid),
        "no breakpoint hit");
  check(tick.wait_for(20ms) == std::future_status::timeout && calls == 0,
        "did not pause");
  link.request(M::BREAKPOINT_UNLOCK, Json{{"uid", hook.node_uid},
                                          {"position", int(Phase::PRE)},
                                          {"desired_status", "FAILURE"},
                                          {"remove_when_done", true}}
                                         .dump());
  auto status = tick.get();
  std::cout << "breakpoint paused, unlocked=" << status << " calls=" << calls
            << '\n';
  check(status == Status::FAILURE && calls == 0 &&
            tree.tickExactlyOnce() == Status::SUCCESS && calls == 1,
        "bad resume or removal");
}

void threaded() {
  Counts counts;
  BT::BehaviorTreeFactory factory;
  factory.registerNodeType<Worker>("Worker", &counts);
  auto tree = factory.createTreeFromText(R"(
    <root BTCPP_format="4"><BehaviorTree ID="Main">
      <Worker out="{value}"/>
    </BehaviorTree></root>)");
  Link link(tree, 48362);
  auto uid = tree.rootNode()->UID();
  for (auto phase : {Phase::PRE, Phase::POST}) {
    link.replace(uid, phase);
    int before = counts.calls;
    auto status = tree.tickWhileRunning();
    std::cout << "thread " << (phase == Phase::PRE ? "PRE" : "POST") << "="
              << status << " calls=" << counts.calls - before << '\n';
    check(status == Status::SUCCESS && counts.calls == before + 1,
          "thread hook");
    link.remove(uid, phase);
  }
}

void running(bool wrapped) {
  Counts counts;
  counts.hold = true;
  BT::BehaviorTreeFactory factory;
  factory.registerNodeType<Worker>("Worker", &counts);
  const std::string branch = R"(<Sequence>
    <SubTree ID="Job" name="job" output="{value}"/>
  </Sequence>)";
  const std::string body =
      wrapped ? R"(<WhileDoElse><AlwaysSuccess name="gate"/>)" + branch +
                    R"(<AlwaysFailure name="result"/></WhileDoElse>)"
              : branch;
  auto tree = factory.createTreeFromText(
      R"(<root BTCPP_format="4" main_tree_to_execute="Main">
        <BehaviorTree ID="Main">)" +
      body + R"(</BehaviorTree>
        <BehaviorTree ID="Job"><Worker out="{output}" _post="posts = posts + 1"/></BehaviorTree>
      </root>)");
  auto bb = tree.rootBlackboard();
  bb->set("value", 0);
  auto local = tree.subtrees.at(1)->blackboard;
  local->set("posts", 0);
  auto& worker = *tree.subtrees.at(1)->nodes.front();
  Link link(tree, wrapped ? 48366 : 48364);
  const auto& children =
      dynamic_cast<BT::ControlNode&>(*tree.rootNode()).children();
  if (wrapped) {
    auto* gate = children.at(0);
    link.replace(gate->UID(), Phase::POST, Status::FAILURE, true);
    auto first = tree.tickExactlyOnce();
    std::cout << "XML before start=" << first << " calls=" << counts.calls
              << '\n';
    check(first == Status::FAILURE && counts.calls == 0 &&
              worker.status() == Status::IDLE,
          "one-shot gate");
  }
  check(tree.tickExactlyOnce() == Status::RUNNING, "initial run");
  auto deadline = std::chrono::steady_clock::now() + 1s;
  while (counts.calls == 0 && std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(1ms);
  check(counts.calls == 1, "worker start");
  if (!wrapped) {
    link.replace(tree.rootNode()->UID(), Phase::PRE);
    auto status = tree.tickExactlyOnce();
    std::cout << "running Sequence PRE=" << status
              << " worker=" << worker.status()
              << " cancelled=" << counts.cancelled << '\n';
    check(status == Status::FAILURE && worker.status() == Status::RUNNING &&
              counts.cancelled == 0,
          "direct parent replacement");
    tree.haltTree();
    return;
  }

  const auto gate = children.at(0)->UID();
  const auto result = children.at(2)->UID();
  // POST runs again even if the gate returned SUCCESS on the previous tick.
  link.replace(gate, Phase::POST);
  auto status = tree.tickExactlyOnce();
  std::cout << "XML gate=" << status << " worker=" << worker.status()
            << " cancelled=" << counts.cancelled << " calls=" << counts.calls
            << " value=" << bb->get<int>("value")
            << " posts=" << local->get<int>("posts") << '\n';
  check(status == Status::FAILURE && worker.status() == Status::IDLE &&
            counts.cancelled == 1 && counts.calls == 1,
        "gated halt");
  link.replace(result, Phase::PRE, Status::SUCCESS, true);
  auto once = tree.tickExactlyOnce();
  auto next = tree.tickExactlyOnce();
  std::cout << "XML result once=" << once << " next=" << next
            << " calls=" << counts.calls << '\n';
  check(once == Status::SUCCESS && next == Status::FAILURE &&
            counts.calls == 1 && bb->get<int>("value") == 0 &&
            local->get<int>("posts") == 0,
        "gated bypass");
  link.remove(gate, Phase::POST);
  counts.hold = false;
  status = tree.tickWhileRunning();
  std::cout << "XML restored=" << status << " calls=" << counts.calls
            << " value=" << bb->get<int>("value")
            << " posts=" << local->get<int>("posts") << '\n';
  check(status == Status::SUCCESS && counts.calls == 2 &&
            bb->get<int>("value") == 2 && local->get<int>("posts") == 1,
        "restored output");
}

void construction() {
  Counts counts;
  BT::BehaviorTreeFactory factory;
  factory.registerNodeType<Worker>("Worker", &counts);
  factory.registerBehaviorTreeFromText(R"(
    <root BTCPP_format="4"><BehaviorTree ID="Main">
      <Worker out="{value}"/>
    </BehaviorTree></root>)");
  auto before = factory.createTree("Main");
  BT::TestNodeConfig config;
  config.return_status = Status::FAILURE;
  factory.addSubstitutionRule("Worker", config);
  auto after = factory.createTree("Main");
  auto original = before.tickWhileRunning();
  auto substituted = after.tickWhileRunning();
  std::cout << "factory existing=" << original << " new=" << substituted
            << " total_calls=" << counts.calls << '\n';
  check(original == Status::SUCCESS && substituted == Status::FAILURE &&
            counts.calls == 1,
        "factory substitution");
}

int main() try {
  std::cout << std::unitbuf << "BT.CPP " << BT::LibraryVersionString()
            << " protocol=" << int(M::kProtocolID) << '\n';
  synchronous();
  breakpoint();
  threaded();
  running(false);
  running(true);
  construction();
} catch (const std::exception& error) {
  std::cerr << error.what() << '\n';
  return 1;
}
