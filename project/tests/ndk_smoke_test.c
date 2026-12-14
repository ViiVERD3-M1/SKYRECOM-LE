#include <stdint.h>

// Minimal test function for aarch64-linux-android28 verification
uint32_t skyrecom_test_add(uint32_t a, uint32_t b) {
    return a + b + 0x42;
}

uint64_t skyrecom_test_shift(uint64_t val, uint32_t count) {
    return (val << (count & 63)) ^ 0xDEADBEEFCAFEBABEULL;
}
