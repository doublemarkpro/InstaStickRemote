#pragma once

#include "ucd2.h"
#include <mbedtls/bignum.h>

class Ucd2Crypto {
public:
    Ucd2Crypto();
    ~Ucd2Crypto();
    Ucd2Crypto(const Ucd2Crypto&) = delete;
    Ucd2Crypto& operator=(const Ucd2Crypto&) = delete;

    bool makePublicKey(uint8_t (&key)[65]);
    bool acceptPeer(ucd2::View key);
    bool seal(ucd2::View message, ucd2::Bytes& frame) const;
    bool open(ucd2::View frame, ucd2::Bytes& message) const;
    void clear();

private:
    mbedtls_mpi privateKey_;
    uint8_t sessionKey_[16]{};
    bool ready_ = false;
};
