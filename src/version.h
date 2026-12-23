#pragma once

namespace bsr {

constexpr char kModVersion[] = "0.4.4";
// Players can only use rollback together if this is the same for both. Raise it whenever the
// network messages change, or anything that changes how the fight plays out.
constexpr int kProtocol = 8;

}  // namespace bsr
