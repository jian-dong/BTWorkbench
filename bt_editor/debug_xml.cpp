#include "debug_xml.h"

#include <QMap>
#include <limits>
#include <stdexcept>
#include <utility>

namespace {
constexpr auto Prefix = "__btw_v1_";

// Match XMLParser::recursivelyCreateSubtree and Tree::getUID. A source node
// gains two ancestors, two gates and one alternate result. Count each SubTree
// instance separately, including its extra instantiation stack frame.
void checkLimits(const QDomElement& node,
                 const QMap<QString, QDomElement>& definitions, int depth,
                 int& nodes) {
  if (node.isNull()) {
    throw std::runtime_error(
        "Missing node or SubTree definition in debug XML.");
  }
  if (depth + 2 > 256) {
    throw std::runtime_error(
        "Debug XML exceeds the runtime nesting limit of 256.");
  }
  nodes += 6;
  if (nodes > std::numeric_limits<uint16_t>::max()) {
    throw std::runtime_error(
        "Debug XML exceeds the runtime limit of 65535 node UIDs.");
  }
  if (node.tagName() == "SubTree") {
    checkLimits(definitions.value(node.attribute("ID")), definitions, depth + 4,
                nodes);
  }
  for (auto child = node.firstChildElement(); !child.isNull();
       child = child.nextSiblingElement()) {
    checkLimits(child, definitions, depth + 3, nodes);
  }
}

void wrap(QDomDocument& doc, QDomElement node, int& ordinal) {
  if (node.attribute("name").startsWith(Prefix)) {
    throw std::runtime_error(
        "Debug XML already prepared or a name uses the reserved __btw_v1_ "
        "prefix.");
  }
  const auto base = QStringLiteral("__btw_v1_%1_").arg(++ordinal);
  auto helper = [&](const QString& type, const QString& role) {
    auto element = doc.createElement(type);
    element.setAttribute("name", base + role);
    return element;
  };
  for (auto child = node.firstChildElement(); !child.isNull();) {
    const auto next = child.nextSiblingElement();
    wrap(doc, child, ordinal);
    child = next;
  }

  // Force exactly one gate's POST result to FAILURE. The outer control then
  // takes its success arm, or the two-child inner control returns failure.
  // Both paths halt a running body through standard ControlNode cleanup.
  auto outer = helper("WhileDoElse", "outer");
  auto inner = helper("WhileDoElse", "inner");
  node.parentNode().replaceChild(outer, node);
  outer.appendChild(helper("AlwaysSuccess", "success"));
  outer.appendChild(inner);
  outer.appendChild(helper("AlwaysSuccess", "result"));
  inner.appendChild(helper("AlwaysSuccess", "failure"));
  inner.appendChild(node);
}
}  // namespace

QDomDocument makeDebugXml(const QDomDocument& source) {
  QMap<QString, QDomElement> definitions;
  for (auto tree = source.documentElement().firstChildElement("BehaviorTree");
       !tree.isNull(); tree = tree.nextSiblingElement("BehaviorTree")) {
    definitions.insert(tree.attribute("ID"), tree.firstChildElement());
  }
  for (const auto& root : std::as_const(definitions)) {
    int nodes = 0;
    checkLimits(root, definitions, 0, nodes);
  }

  auto doc = source.cloneNode(true).toDocument();
  int ordinal = 0;
  for (auto tree = doc.documentElement().firstChildElement("BehaviorTree");
       !tree.isNull(); tree = tree.nextSiblingElement("BehaviorTree")) {
    wrap(doc, tree.firstChildElement(), ordinal);
  }
  return doc;
}

std::optional<DummyGates> debugGatesFor(const QDomElement& target) {
  const auto inner = target.parentNode().toElement();
  const auto name = inner.attribute("name");
  if (inner.tagName() != "WhileDoElse" || !name.startsWith(Prefix) ||
      !name.endsWith("_inner")) {
    return std::nullopt;
  }
  const auto base = name.chopped(5);
  const auto outer = inner.parentNode().toElement();
  const auto success = outer.firstChildElement();
  const auto result = inner.nextSiblingElement();
  const auto failure = inner.firstChildElement();
  auto leaf = [&](const QDomElement& node, const QString& role) {
    return node.tagName() == "AlwaysSuccess" &&
           node.attribute("name") == base + role &&
           node.firstChildElement().isNull();
  };
  if (outer.tagName() != "WhileDoElse" ||
      outer.attribute("name") != base + "outer" || !leaf(success, "success") ||
      success.nextSiblingElement() != inner || !leaf(result, "result") ||
      !result.nextSiblingElement().isNull() || !leaf(failure, "failure") ||
      failure.nextSiblingElement() != target ||
      !target.nextSiblingElement().isNull()) {
    return std::nullopt;
  }
  return DummyGates{success.attribute("_uid").toInt(),
                    failure.attribute("_uid").toInt()};
}
