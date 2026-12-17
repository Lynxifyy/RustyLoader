#pragma once

/**
 * @file Vtable.hpp
 * @brief RTTI-backed vtable resolver API.
 */

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "pl/Export.hpp"

namespace pl::memory {

/**
 * @brief Resolves the function pointer stored in a primary vtable slot.
 *
 * @param typeInfoName Itanium ABI RTTI typeinfo-name object symbol
 *        ("_ZTS9CameraAPI") or its stored name string ("9CameraAPI").
 * @param slot Function slot index from the vtable address point.
 * @param moduleName Loaded library name or path.
 * @return Function pointer stored in the slot, or 0 when it cannot be resolved.
 */
PL_EXPORT uintptr_t resolveVtableFunction(std::string_view typeInfoName,
                                          size_t slot,
                                          std::string_view moduleName);

/**
 * @brief Resolves the address of a class's primary vtable (its address point).
 *
 * The replay codec writes a vptr by hand for the stream types it constructs on the stack without
 * running their constructors, and resolving the vtable is the only way to get it without calling a
 * constructor whose symbol may not be exported.
 *
 * @param typeInfoName Itanium RTTI typeinfo-name object symbol or its stored name string.
 * @param moduleName Loaded library name or path.
 * @return The vtable address, or 0 when it cannot be resolved.
 */
PL_EXPORT uintptr_t resolveVtable(std::string_view typeInfoName,
                                  std::string_view moduleName);

} // namespace pl::memory
