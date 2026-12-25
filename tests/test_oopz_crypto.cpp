#include "capture/OopzCloudApiClient.h"
#include "capture/OopzCrypto.h"

#include <iostream>
#include <string>
#include <vector>

#define ASSERT_TRUE(cond) \
    do { if (!(cond)) { std::cerr << "FAIL at line " << __LINE__ << ": " #cond "\n"; return 1; } } while (0)

int main() {
    using namespace oopz;

    // 1. DPAPI per-user encryption round-trip
    const std::string secret = "eyJhbGciOiJIUzI1NiIsInR5cCI6IkpXVCJ9.test_payload_12345";
    const std::string protectedB64 = OopzCrypto::DpapiProtectToBase64(secret);
    ASSERT_TRUE(!protectedB64.empty() && protectedB64 != secret);
    const std::string restored = OopzCrypto::DpapiUnprotectFromBase64(protectedB64);
    ASSERT_TRUE(restored == secret);

    // 2. MD5 hex vector
    ASSERT_TRUE(OopzCrypto::Md5Hex("abc") == "900150983cd24fb0d6963f7d28e17f72");

    // 3. UUID v4 format
    const std::string u1 = OopzCrypto::GenerateUuidV4();
    const std::string u2 = OopzCrypto::GenerateUuidV4();
    ASSERT_TRUE(u1.size() == 36 && u1[14] == '4' && u1 != u2);

    // 4. Built-in RSA-2048 PKCS#1v15 SHA-256 signing via Windows CNG
    const std::string pem = OopzCrypto::GetBuiltinWebSigningKeyPem();
    ASSERT_TRUE(pem.find("BEGIN PRIVATE KEY") != std::string::npos);
    std::string sigB64;
    ASSERT_TRUE(OopzCrypto::RsaSignPkcs1Sha256Base64(pem, "900150983cd24fb0d6963f7d28e17f721700000000000", sigB64));
    std::vector<uint8_t> sigBytes;
    ASSERT_TRUE(OopzCrypto::Base64Decode(sigB64, sigBytes));
    ASSERT_TRUE(sigBytes.size() == 256); // 2048-bit RSA signature

    // 5. Built-in RSA-2048 OAEP-SHA256 password encryption via Windows CNG
    const std::string mod = OopzCrypto::GetBuiltinPasswordModulusB64Url();
    std::string encPwdB64;
    ASSERT_TRUE(OopzCrypto::RsaEncryptOaepSha256Base64(mod, "TestPassword123!", encPwdB64));
    std::vector<uint8_t> encBytes;
    ASSERT_TRUE(OopzCrypto::Base64Decode(encPwdB64, encBytes));
    ASSERT_TRUE(encBytes.size() == 256); // 2048-bit RSA-OAEP ciphertext

    // 6. Gateway -> WebSocket route pairing
    ASSERT_TRUE(OopzCloudApiClient::ResolveWsUrlForBaseUrl("https://gateway.oopz.cn") == "wss://ws.oopz.cn");
    ASSERT_TRUE(OopzCloudApiClient::ResolveWsUrlForBaseUrl("https://gateway1.oopz.cn/") == "wss://ws1.oopz.cn");

    std::cout << "test_oopz_crypto PASSED\n";
    return 0;
}
