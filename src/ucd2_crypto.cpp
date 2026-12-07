#include "ucd2_crypto.h"

#include <esp_system.h>
#include <mbedtls/ecdh.h>
#include <mbedtls/gcm.h>
#include <mbedtls/md.h>
#include <mbedtls/platform_util.h>
#include <cstring>

namespace {
constexpr uint8_t EncryptionOption[] = {0x40, 0x1D, 0x03};
constexpr size_t NonceOffset = ucd2::PlainHeaderSize + sizeof(EncryptionOption);
constexpr size_t NonceSize = 12;
constexpr size_t TagOffset = NonceOffset + NonceSize;
constexpr size_t TagSize = 16;
static_assert(TagOffset + TagSize == ucd2::EncryptedHeaderSize, "Incorrect scheme-3 header size");

int randomBytes(void*, unsigned char* output, size_t size) {
    esp_fill_random(output, size);
    return 0;
}

bool deriveSessionKey(const uint8_t (&secret)[32], uint8_t (&sessionKey)[16]) {
    static const uint8_t salt[] = "UCD2-ENCRYPT";
    static const uint8_t infoBlock[] = "AES-SESSION-KEY\x01";
    const auto* sha256 = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    uint8_t prk[32];
    uint8_t expanded[32];
    // RFC 5869 extract and one expand block. Arduino's ESP32 SDK omits mbedtls_hkdf().
    const bool ok = sha256 &&
        !mbedtls_md_hmac(sha256, salt, sizeof(salt) - 1, secret, sizeof(secret), prk) &&
        !mbedtls_md_hmac(sha256, prk, sizeof(prk), infoBlock, sizeof(infoBlock) - 1, expanded);
    if (ok) std::memcpy(sessionKey, expanded, sizeof(sessionKey));
    mbedtls_platform_zeroize(prk, sizeof(prk));
    mbedtls_platform_zeroize(expanded, sizeof(expanded));
    return ok;
}
}  // namespace

Ucd2Crypto::Ucd2Crypto() { mbedtls_mpi_init(&privateKey_); }
Ucd2Crypto::~Ucd2Crypto() { clear(); }

void Ucd2Crypto::clear() {
    mbedtls_mpi_free(&privateKey_);
    mbedtls_platform_zeroize(sessionKey_, sizeof(sessionKey_));
    ready_ = false;
}

bool Ucd2Crypto::makePublicKey(uint8_t (&key)[65]) {
    clear();
    mbedtls_ecp_group group;
    mbedtls_ecp_point point;
    mbedtls_ecp_group_init(&group);
    mbedtls_ecp_point_init(&point);
    size_t size = 0;
    const bool ok = !mbedtls_ecp_group_load(&group, MBEDTLS_ECP_DP_SECP256R1) &&
        !mbedtls_ecp_gen_keypair(&group, &privateKey_, &point, randomBytes, nullptr) &&
        !mbedtls_ecp_point_write_binary(&group, &point, MBEDTLS_ECP_PF_UNCOMPRESSED, &size, key, sizeof(key)) &&
        size == sizeof(key);
    mbedtls_ecp_point_free(&point);
    mbedtls_ecp_group_free(&group);
    if (!ok) clear();
    return ok;
}

bool Ucd2Crypto::acceptPeer(ucd2::View key) {
    if (key.size != 65 || key.data[0] != 4 || mbedtls_mpi_cmp_int(&privateKey_, 0) <= 0) {
        clear();
        return false;
    }
    uint8_t secret[32];
    mbedtls_ecp_group group;
    mbedtls_ecp_point point;
    mbedtls_mpi shared;
    mbedtls_ecp_group_init(&group);
    mbedtls_ecp_point_init(&point);
    mbedtls_mpi_init(&shared);
    ready_ = !mbedtls_ecp_group_load(&group, MBEDTLS_ECP_DP_SECP256R1) &&
        !mbedtls_ecp_point_read_binary(&group, &point, key.data, key.size) &&
        !mbedtls_ecp_check_pubkey(&group, &point) &&
        !mbedtls_ecdh_compute_shared(&group, &shared, &point, &privateKey_, randomBytes, nullptr) &&
        !mbedtls_mpi_write_binary(&shared, secret, sizeof(secret)) &&
        deriveSessionKey(secret, sessionKey_);
    mbedtls_platform_zeroize(secret, sizeof(secret));
    mbedtls_mpi_free(&shared);
    mbedtls_ecp_point_free(&point);
    mbedtls_ecp_group_free(&group);
    mbedtls_mpi_free(&privateKey_);
    if (!ready_) clear();
    return ready_;
}

bool Ucd2Crypto::seal(ucd2::View message, ucd2::Bytes& frame) const {
    if (!ready_ || frame.size() != ucd2::PlainHeaderSize) return false;
    frame.resize(ucd2::EncryptedHeaderSize + message.size);
    std::memcpy(frame.data() + ucd2::PlainHeaderSize, EncryptionOption, sizeof(EncryptionOption));
    esp_fill_random(frame.data() + NonceOffset, NonceSize);
    mbedtls_gcm_context gcm;
    mbedtls_gcm_init(&gcm);
    const bool ok = !mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, sessionKey_, 128) &&
        !mbedtls_gcm_crypt_and_tag(&gcm, MBEDTLS_GCM_ENCRYPT, message.size, frame.data() + NonceOffset,
                                  NonceSize, frame.data(), ucd2::PlainHeaderSize, message.data,
                                  frame.data() + ucd2::EncryptedHeaderSize, TagSize, frame.data() + TagOffset);
    mbedtls_gcm_free(&gcm);
    return ok;
}

bool Ucd2Crypto::open(ucd2::View frame, ucd2::Bytes& message) const {
    if (!ready_ || frame.size < ucd2::EncryptedHeaderSize + 4 ||
        std::memcmp(frame.data + ucd2::PlainHeaderSize, EncryptionOption, sizeof(EncryptionOption))) return false;
    message.resize(frame.size - ucd2::EncryptedHeaderSize - 4);
    mbedtls_gcm_context gcm;
    mbedtls_gcm_init(&gcm);
    const bool ok = !mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, sessionKey_, 128) &&
        !mbedtls_gcm_auth_decrypt(&gcm, message.size(), frame.data + NonceOffset, NonceSize,
                                  frame.data, ucd2::PlainHeaderSize, frame.data + TagOffset, TagSize,
                                  frame.data + ucd2::EncryptedHeaderSize, message.data());
    mbedtls_gcm_free(&gcm);
    return ok;
}
