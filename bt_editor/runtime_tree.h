#ifndef RUNTIME_TREE_H
#define RUNTIME_TREE_H

#include "bt_editor_base.h"
#include "debug_xml.h"

struct RuntimeNodeLocation {
  QString tree;
  int index;
};

struct RuntimeSubtree {
  QString name;
  QString blackboard;
  AbsBehaviorTree tree;
};

struct RuntimeTree {
  std::vector<RuntimeSubtree> subtrees;
  std::unordered_map<int, RuntimeNodeLocation> nodes_by_uid;
  std::unordered_map<int, DummyGates> dummy_gates;
  std::unordered_map<int, int> targets_by_gate;
  QString library_version;
  bool supports_dummy_hooks = false;
};

// Parse the instance XML emitted by Groot2Publisher and FileLogger2.
// Each scene includes its synthetic Root at index 0. Publisher UIDs only
// refer to the real nodes at indices 1 and above.
RuntimeTree parseRuntimeTree(const QByteArray& xml);

#endif
