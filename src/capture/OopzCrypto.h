#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace oopz {

class OopzCrypto {
public:
    // Windows DPAPI per-user encryption for persisting optional credentials safely
    static std::string DpapiProtectToBase64(const std::string& plaintext);
    static std::string DpapiUnprotectFromBase64(const std::string& base64Cipher);

    // Base64 / Base64URL helpers
    static std::string Base64Encode(const uint8_t* data, size_t len);
    static bool Base64Decode(const std::string& b64, std::vector<uint8_t>& out);
    static bool Base64UrlDecode(const std::string& b64url, std::vector<uint8_t>& out);

    // Hashing & UUID v4
    static std::string Md5Hex(const std::string& input);
    static bool Sha256Bytes(const uint8_t* data, size_t len, uint8_t outHash[32]);
    static std::string GenerateUuidV4();

    // RSA-PKCS1v15-SHA256 signing using PKCS#8 PEM private key (Windows CNG)
    static bool RsaSignPkcs1Sha256Base64(const std::string& privateKeyPem,
                                        const std::string& message,
                                        std::string& outBase64Sig);

    // RSA-OAEP-SHA256 encryption using JWK base64url modulus n and e=65537 (Windows CNG)
    static bool RsaEncryptOaepSha256Base64(const std::string& modulusBase64Url,
                                         const std::string& plaintext,
                                         std::string& outBase64Cipher);

    // Built-in OOPZ web client public signing parameters (from MIT-licensed Oopzbot-SDK)
    static std::string GetBuiltinWebSigningKeyPem();
    static std::string GetBuiltinPasswordModulusB64Url();
};

} // namespace oopz
