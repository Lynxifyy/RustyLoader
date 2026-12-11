#pragma once

#ifdef __cplusplus
#define RUSTYLOADER_MAYBE_UNUSED [[maybe_unused]]
#else
#define RUSTYLOADER_MAYBE_UNUSED
#endif
// The old spelling stays as an alias so a source file that has not been updated still compiles.
#define SWEETLOADER_MAYBE_UNUSED RUSTYLOADER_MAYBE_UNUSED

#if defined(RUSTYLOADER_EXPORT) || defined(SWEETLOADER_EXPORT)
#define PLAPI [[maybe_unused]] __attribute__((visibility("default")))
#else
#define PLAPI [[maybe_unused]]
#endif

#ifdef __cplusplus
#define PLCAPI extern "C" PLAPI
#else
#define PLCAPI extern PLAPI
#endif