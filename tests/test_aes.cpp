// Unit tests for AES (ntr_common): against the published test vectors.
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "ntr/aes.hpp"

static int failures = 0;
#define CHECK(cond)                                                                    \
    do {                                                                               \
        if (!(cond)) {                                                                 \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                                \
        }                                                                              \
    } while (0)

using Bytes = std::vector<std::uint8_t>;

static Bytes hex(const char* s) {
    Bytes b;
    for (; s[0] && s[1]; s += 2) b.push_back(std::uint8_t(std::stoi(std::string(s, 2), nullptr, 16)));
    return b;
}

static std::array<std::uint8_t, 16> key_of(const Bytes& b) {
    std::array<std::uint8_t, 16> k{};
    std::copy(b.begin(), b.begin() + 16, k.begin());
    return k;
}

static void test_aes() {
    // FIPS 197, appendix C.1.
    const ntr::Aes128 aes(key_of(hex("000102030405060708090a0b0c0d0e0f")));
    const Bytes plain = hex("00112233445566778899aabbccddeeff"), cipher = hex("69c4e0d86a7b0430d8cdb78070b4c55a");
    std::uint8_t out[16];
    aes.encrypt_block(plain.data(), out);
    CHECK(Bytes(out, out + 16) == cipher);
    aes.decrypt_block(cipher.data(), out);
    CHECK(Bytes(out, out + 16) == plain);

    // NIST SP 800-38A, F.2.1 and F.2.2: CBC, two blocks.
    const ntr::Aes128 cbc(key_of(hex("2b7e151628aed2a6abf7158809cf4f3c")));
    const Bytes pt = hex("6bc1bee22e409f96e93d7e117393172aae2d8a571e03ac9c9eb76fac45af8e51");
    const Bytes ct = hex("7649abac8119b246cee98e9b12e9197d5086cb9b507219ee95db113a917678b2");
    std::array<std::uint8_t, 16> iv;
    std::memcpy(iv.data(), hex("000102030405060708090a0b0c0d0e0f").data(), 16);
    Bytes buf(32);
    cbc.cbc_encrypt(iv, pt.data(), buf.data(), 32);
    CHECK(buf == ct);
    std::memcpy(iv.data(), hex("000102030405060708090a0b0c0d0e0f").data(), 16);
    cbc.cbc_decrypt(iv, ct.data(), buf.data(), 32);
    CHECK(buf == pt);
    // In place, and in two pieces.
    Bytes inplace = ct;
    std::memcpy(iv.data(), hex("000102030405060708090a0b0c0d0e0f").data(), 16);
    cbc.cbc_decrypt(iv, inplace.data(), inplace.data(), 16);
    cbc.cbc_decrypt(iv, inplace.data() + 16, inplace.data() + 16, 16);
    CHECK(inplace == pt);
}

int main() {
    test_aes();
    if (failures) {
        std::fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("ok\n");
    return 0;
}
