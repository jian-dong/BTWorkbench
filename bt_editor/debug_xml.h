#pragma once

#include <QDomDocument>
#include <optional>

// Work only on a deep copy of a validated, combined editor document.
QDomDocument makeDebugXml(const QDomDocument& source);

struct DummyGates {
  int success;
  int failure;
};

// Match the actual surrounding nodes in the publisher's instance XML.
std::optional<DummyGates> debugGatesFor(const QDomElement& target);
