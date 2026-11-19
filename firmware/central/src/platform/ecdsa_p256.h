#pragma once
// SHA-256 and ECDSA P-256 verification with the core's mbedTLS.
#include <stddef.h>
#include <stdint.h>

namespace ecdsa_p256 {
void sha256(const uint8_t* data, size_t len, uint8_t out[32]);
// key: X||Y (64 bytes), sig: r||s (64 bytes) over hash (32 bytes).
bool verify(const uint8_t key[64], const uint8_t hash[32], const uint8_t sig[64]);
}  // namespace ecdsa_p256
