#include "pl/replay/WorldSeam.hpp"

namespace pl::replay {

WorldSeam ResolveWorldSeamWith(SlotResolver resolver, const WorldOffsets &offsets,
                               std::string_view moduleName) {
  WorldSeam seam;
  if (resolver == nullptr || !offsets.valid()) return seam;
  const std::string type = ItaniumTypeName(offsets.blockClass);
  seam.setBlock = resolver(type, offsets.setBlockSlot, moduleName);
  seam.setTime = resolver(type, offsets.setTimeSlot, moduleName);
  seam.getTime = resolver(type, offsets.getTimeSlot, moduleName);
  if (!seam.complete()) return WorldSeam{};
  return seam;
}

}  // namespace pl::replay
