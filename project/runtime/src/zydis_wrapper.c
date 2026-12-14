/*
 * SKYRECOM LE — Zydis v4.1.0 (MIT License) Amalgamated Decoder Wrapper
 *
 * Compiles ONLY the x86-32 instruction decoder (no formatter, no encoder, no AVX-512/KNC)
 * for minimal binary footprint and maximum decode throughput on ARM64 Android & host.
 */
#define ZYDIS_STATIC_BUILD  1
#define ZYCORE_STATIC_BUILD 1

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wunused-parameter"
#pragma clang diagnostic ignored "-Wsign-conversion"
#pragma clang diagnostic ignored "-Wimplicit-fallthrough"
#endif

#include "../../third_party/zydis/amalgamated-dist/Zydis.c"

#if defined(__clang__)
#pragma clang diagnostic pop
#endif
