#ifndef PRODUCT_ROUTE_LOGIC_H
#define PRODUCT_ROUTE_LOGIC_H

#include <stdint.h>

// Pure transition planner for the mutually exclusive product valves.
// Keeping the decision here makes the "no edges on a repeated request"
// guarantee testable without Arduino peripherals.
namespace ProductRouteLogic {

enum class Valve : uint8_t { NONE = 0, HEADS, BODY, TAILS };

struct Active {
  bool heads = false;
  bool body = false;
  bool tails = false;

  constexpr Active() = default;
  constexpr Active(bool headsOpen, bool bodyOpen, bool tailsOpen)
      : heads(headsOpen), body(bodyOpen), tails(tailsOpen) {}
};

struct Plan {
  Valve close[3] = {Valve::NONE, Valve::NONE, Valve::NONE};
  uint8_t closeCount = 0;
  Valve open = Valve::NONE;

  bool changed() const { return closeCount > 0 || open != Valve::NONE; }
};

inline bool isOpen(const Active& active, Valve valve) {
  switch (valve) {
  case Valve::HEADS:
    return active.heads;
  case Valve::BODY:
    return active.body;
  case Valve::TAILS:
    return active.tails;
  case Valve::NONE:
  default:
    return false;
  }
}

// A repeated request for the already active route is a no-op. Other open
// valves are closed first, and only a valve that is actually closed is opened.
// That keeps break-before-make behaviour when switching routes without pulsing
// the target low on every control tick.
inline Plan plan(const Active& active, Valve target) {
  Plan result;
  if (target == Valve::NONE) {
    if (active.heads) result.close[result.closeCount++] = Valve::HEADS;
    if (active.body) result.close[result.closeCount++] = Valve::BODY;
    if (active.tails) result.close[result.closeCount++] = Valve::TAILS;
    return result;
  }
  if (active.heads && target != Valve::HEADS) {
    result.close[result.closeCount++] = Valve::HEADS;
  }
  if (active.body && target != Valve::BODY) {
    result.close[result.closeCount++] = Valve::BODY;
  }
  if (active.tails && target != Valve::TAILS) {
    result.close[result.closeCount++] = Valve::TAILS;
  }
  if (!isOpen(active, target)) result.open = target;
  return result;
}

} // namespace ProductRouteLogic

#endif // PRODUCT_ROUTE_LOGIC_H
