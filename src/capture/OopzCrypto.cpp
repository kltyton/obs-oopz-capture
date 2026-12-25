#include "capture/OopzCrypto.h"

#include <windows.h>
#include <bcrypt.h>
#include <wincrypt.h>

#include <cstdio>
#include <cstring>

namespace oopz {

namespace {

constexpr const char* kXorMask = "obs-oopz-web-client-pub";

constexpr const char* kPackedWebSigningKeyB64 =
    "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";

constexpr const char* kPackedPasswordModulusB64 =
    "GARKHloqBhEcRRwgYCcdXBBDRno3LSVYEDoVX0InLlhCJzN1NQIkCFw8fyoiKQItNkkFOEUiakMyCl4BBQ0hKEZFGA0tWwceex49HD9oWiAjd1s+BlxdQksbWA0rFAZ0DCM3GEgoJDdFBAcLOhs3QRQZUV0LHWtYCykiWDgrAAAGBQ4rPRhqGhQSGVo2SzAwAjxERxYQSlIIIwJZK0dIPDMtD0F/LFo4HUlOXU8aMicGDh4edzgkDwZPJF02LgkbekAXOEZSH18kDUJbKhwjLhNLZSoOXR9MMiM2SDIuCh0cE3Q9Ai5ZVzVLISkfF0VEPRRJUhgkKBogVV0RElsGFWw9CTo4FSItCm5bMxEWOxhlAERWJDsUGTY9AUNIJQAOQy4zGTNfLnU1NAg/IRFBWQcHP14wFxp6GVhZCEM7SCYGJzUbXnUoDB8fSC0DOBgHDj0WBxd8";

std::string UnpackXorBase64(const char* packedB64) {
    std::vector<uint8_t> raw;
    if (!OopzCrypto::Base64Decode(packedB64, raw) || raw.empty()) return {};
    const size_t maskLen = std::strlen(kXorMask);
    std::string out(raw.size(), '\0');
    for (size_t i = 0; i < raw.size(); ++i) {
        out[i] = static_cast<char>(raw[i] ^ static_cast<uint8_t>(kXorMask[i % maskLen]));
    }
    return out;
}

std::string NormalizePem(const std::string& raw) {
    std::string s = raw;
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n')) {
        s.erase(s.begin());
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) {
        s.pop_back();
    }
    if (s.size() >= 2 && ((s.front() == '"' && s.back() == '"') || (s.front() == '\'' && s.back() == '\''))) {
        s = s.substr(1, s.size() - 2);
    }
    // Unescape literal \n sequences if user pasted single-line env PEM
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size()) {
            if (s[i + 1] == 'n') {
                out.push_back('\n');
                ++i;
                continue;
            }
            if (s[i + 1] == 'r') {
                ++i;
                continue;
            }
        }
        out.push_back(s[i]);
    }
    return out;
}

bool ComputeHashBytes(LPCWSTR algId, const uint8_t* data, size_t len, std::vector<uint8_t>& outDigest) {
    BCRYPT_ALG_HANDLE hAlg = nullptr;
    BCRYPT_HASH_HANDLE hHash = nullptr;
    bool ok = false;

    if (BCryptOpenAlgorithmProvider(&hAlg, algId, nullptr, 0) == 0) {
        DWORD hashLen = 0;
        DWORD cbRes = 0;
        if (BCryptGetProperty(hAlg, BCRYPT_HASH_LENGTH, reinterpret_cast<PUCHAR>(&hashLen),
                              sizeof(hashLen), &cbRes, 0) == 0 && hashLen > 0) {
            outDigest.resize(hashLen);
            if (BCryptCreateHash(hAlg, &hHash, nullptr, 0, nullptr, 0, 0) == 0) {
                if (BCryptHashData(hHash, const_cast<PUCHAR>(data), static_cast<ULONG>(len), 0) == 0 &&
                    BCryptFinishHash(hHash, outDigest.data(), hashLen, 0) == 0) {
                    ok = true;
                }
                BCryptDestroyHash(hHash);
            }
        }
        BCryptCloseAlgorithmProvider(hAlg, 0);
    }
    return ok;
}

} // namespace

std::string OopzCrypto::Base64Encode(const uint8_t* data, size_t len) {
    if (!data || len == 0) return {};
    DWORD outLen = 0;
    if (!CryptBinaryToStringA(data, static_cast<DWORD>(len),
                              CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF,
                              nullptr, &outLen)) {
        return {};
    }
    std::string out(outLen, '\0');
    if (!CryptBinaryToStringA(data, static_cast<DWORD>(len),
                              CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF,
                              out.data(), &outLen)) {
        return {};
    }
    while (!out.empty() && out.back() == '\0') out.pop_back();
    return out;
}

bool OopzCrypto::Base64Decode(const std::string& b64, std::vector<uint8_t>& out) {
    out.clear();
    if (b64.empty()) return true;
    DWORD binLen = 0;
    if (!CryptStringToBinaryA(b64.c_str(), static_cast<DWORD>(b64.size()),
                              CRYPT_STRING_BASE64, nullptr, &binLen, nullptr, nullptr)) {
        return false;
    }
    out.resize(binLen);
    if (!CryptStringToBinaryA(b64.c_str(), static_cast<DWORD>(b64.size()),
                              CRYPT_STRING_BASE64, out.data(), &binLen, nullptr, nullptr)) {
        out.clear();
        return false;
    }
    out.resize(binLen);
    return true;
}

bool OopzCrypto::Base64UrlDecode(const std::string& b64url, std::vector<uint8_t>& out) {
    std::string stdB64 = b64url;
    for (char& c : stdB64) {
        if (c == '-') c = '+';
        else if (c == '_') c = '/';
    }
    while (stdB64.size() % 4 != 0) stdB64.push_back('=');
    return Base64Decode(stdB64, out);
}

std::string OopzCrypto::DpapiProtectToBase64(const std::string& plaintext) {
    if (plaintext.empty()) return {};
    DATA_BLOB inBlob{};
    inBlob.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(plaintext.data()));
    inBlob.cbData = static_cast<DWORD>(plaintext.size());
    DATA_BLOB outBlob{};
    if (!CryptProtectData(&inBlob, L"obs-oopz-capture", nullptr, nullptr, nullptr,
                          CRYPTPROTECT_UI_FORBIDDEN, &outBlob)) {
        return {};
    }
    std::string encoded = Base64Encode(outBlob.pbData, outBlob.cbData);
    LocalFree(outBlob.pbData);
    return encoded;
}

std::string OopzCrypto::DpapiUnprotectFromBase64(const std::string& base64Cipher) {
    if (base64Cipher.empty()) return {};
    std::vector<uint8_t> cipher;
    if (!Base64Decode(base64Cipher, cipher) || cipher.empty()) return {};
    DATA_BLOB inBlob{};
    inBlob.pbData = cipher.data();
    inBlob.cbData = static_cast<DWORD>(cipher.size());
    DATA_BLOB outBlob{};
    if (!CryptUnprotectData(&inBlob, nullptr, nullptr, nullptr, nullptr,
                            CRYPTPROTECT_UI_FORBIDDEN, &outBlob)) {
        return {};
    }
    std::string plain(reinterpret_cast<const char*>(outBlob.pbData), outBlob.cbData);
    SecureZeroMemory(outBlob.pbData, outBlob.cbData);
    LocalFree(outBlob.pbData);
    return plain;
}

std::string OopzCrypto::Md5Hex(const std::string& input) {
    std::vector<uint8_t> digest;
    if (!ComputeHashBytes(BCRYPT_MD5_ALGORITHM,
                          reinterpret_cast<const uint8_t*>(input.data()),
                          input.size(), digest) || digest.size() != 16) {
        return {};
    }
    static constexpr char kHex[] = "0123456789abcdef";
    std::string hex;
    hex.reserve(32);
    for (uint8_t b : digest) {
        hex.push_back(kHex[(b >> 4) & 0x0F]);
        hex.push_back(kHex[b & 0x0F]);
    }
    return hex;
}

bool OopzCrypto::Sha256Bytes(const uint8_t* data, size_t len, uint8_t outHash[32]) {
    std::vector<uint8_t> digest;
    if (!ComputeHashBytes(BCRYPT_SHA256_ALGORITHM, data, len, digest) || digest.size() != 32) {
        return false;
    }
    std::memcpy(outHash, digest.data(), 32);
    return true;
}

std::string OopzCrypto::GenerateUuidV4() {
    uint8_t rnd[16]{};
    BCryptGenRandom(nullptr, rnd, sizeof(rnd), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    rnd[6] = static_cast<uint8_t>((rnd[6] & 0x0Fu) | 0x40u);
    rnd[8] = static_cast<uint8_t>((rnd[8] & 0x3Fu) | 0x80u);
    char buf[40];
    std::snprintf(buf, sizeof(buf),
                  "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
                  rnd[0], rnd[1], rnd[2], rnd[3],
                  rnd[4], rnd[5], rnd[6], rnd[7],
                  rnd[8], rnd[9], rnd[10], rnd[11],
                  rnd[12], rnd[13], rnd[14], rnd[15]);
    return std::string(buf);
}

bool OopzCrypto::RsaSignPkcs1Sha256Base64(const std::string& privateKeyPem,
                                         const std::string& message,
                                         std::string& outBase64Sig) {
    outBase64Sig.clear();
    const std::string pem = NormalizePem(privateKeyPem);
    if (pem.empty()) return false;

    DWORD derLen = 0;
    if (!CryptStringToBinaryA(pem.c_str(), static_cast<DWORD>(pem.size()),
                              CRYPT_STRING_BASE64HEADER, nullptr, &derLen, nullptr, nullptr)) {
        return false;
    }
    std::vector<uint8_t> der(derLen);
    if (!CryptStringToBinaryA(pem.c_str(), static_cast<DWORD>(pem.size()),
                              CRYPT_STRING_BASE64HEADER, der.data(), &derLen, nullptr, nullptr)) {
        return false;
    }

    void* cngBlob = nullptr;
    DWORD cngBlobLen = 0;

    // First try PKCS#8 PrivateKeyInfo ("-----BEGIN PRIVATE KEY-----")
    CRYPT_PRIVATE_KEY_INFO* pki = nullptr;
    DWORD pkiLen = 0;
    if (CryptDecodeObjectEx(X509_ASN_ENCODING | PKCS_7_ASN_ENCODING,
                            PKCS_PRIVATE_KEY_INFO, der.data(), derLen,
                            CRYPT_DECODE_ALLOC_FLAG, nullptr, &pki, &pkiLen) && pki) {
        CryptDecodeObjectEx(X509_ASN_ENCODING | PKCS_7_ASN_ENCODING,
                            CNG_RSA_PRIVATE_KEY_BLOB,
                            pki->PrivateKey.pbData, pki->PrivateKey.cbData,
                            CRYPT_DECODE_ALLOC_FLAG, nullptr, &cngBlob, &cngBlobLen);
        LocalFree(pki);
    }

    // Fallback: PKCS#1 RSAPrivateKey ("-----BEGIN RSA PRIVATE KEY-----")
    if (!cngBlob) {
        CryptDecodeObjectEx(X509_ASN_ENCODING | PKCS_7_ASN_ENCODING,
                            CNG_RSA_PRIVATE_KEY_BLOB, der.data(), derLen,
                            CRYPT_DECODE_ALLOC_FLAG, nullptr, &cngBlob, &cngBlobLen);
    }
    if (!cngBlob || cngBlobLen == 0) return false;

    BCRYPT_ALG_HANDLE hAlg = nullptr;
    BCRYPT_KEY_HANDLE hKey = nullptr;
    bool ok = false;

    if (BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_RSA_ALGORITHM, nullptr, 0) == 0) {
        if (BCryptImportKeyPair(hAlg, nullptr, BCRYPT_RSAPRIVATE_BLOB, &hKey,
                                static_cast<PUCHAR>(cngBlob), cngBlobLen, 0) == 0) {
            uint8_t hash[32]{};
            if (Sha256Bytes(reinterpret_cast<const uint8_t*>(message.data()), message.size(), hash)) {
                BCRYPT_PKCS1_PADDING_INFO padInfo{};
                padInfo.pszAlgId = BCRYPT_SHA256_ALGORITHM;
                ULONG sigLen = 0;
                if (BCryptSignHash(hKey, &padInfo, hash, sizeof(hash),
                                   nullptr, 0, &sigLen, BCRYPT_PAD_PKCS1) == 0 && sigLen > 0) {
                    std::vector<uint8_t> sig(sigLen);
                    ULONG written = 0;
                    if (BCryptSignHash(hKey, &padInfo, hash, sizeof(hash),
                                       sig.data(), sigLen, &written, BCRYPT_PAD_PKCS1) == 0) {
                        outBase64Sig = Base64Encode(sig.data(), written);
                        ok = !outBase64Sig.empty();
                    }
                }
            }
            BCryptDestroyKey(hKey);
        }
        BCryptCloseAlgorithmProvider(hAlg, 0);
    }

    SecureZeroMemory(cngBlob, cngBlobLen);
    LocalFree(cngBlob);
    return ok;
}

bool OopzCrypto::RsaEncryptOaepSha256Base64(const std::string& modulusBase64Url,
                                          const std::string& plaintext,
                                          std::string& outBase64Cipher) {
    outBase64Cipher.clear();
    std::vector<uint8_t> modBytes;
    if (!Base64UrlDecode(modulusBase64Url, modBytes) || modBytes.size() < 128) {
        return false;
    }

    static constexpr uint8_t kExp[3] = {0x01, 0x00, 0x01}; // 65537 (AQAB)
    std::vector<uint8_t> blob(sizeof(BCRYPT_RSAKEY_BLOB) + sizeof(kExp) + modBytes.size());
    auto* hdr = reinterpret_cast<BCRYPT_RSAKEY_BLOB*>(blob.data());
    hdr->Magic = BCRYPT_RSAPUBLIC_MAGIC;
    hdr->BitLength = static_cast<ULONG>(modBytes.size() * 8);
    hdr->cbPublicExp = sizeof(kExp);
    hdr->cbModulus = static_cast<ULONG>(modBytes.size());
    hdr->cbPrime1 = 0;
    hdr->cbPrime2 = 0;

    std::memcpy(blob.data() + sizeof(BCRYPT_RSAKEY_BLOB), kExp, sizeof(kExp));
    std::memcpy(blob.data() + sizeof(BCRYPT_RSAKEY_BLOB) + sizeof(kExp), modBytes.data(), modBytes.size());

    BCRYPT_ALG_HANDLE hAlg = nullptr;
    BCRYPT_KEY_HANDLE hKey = nullptr;
    bool ok = false;

    if (BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_RSA_ALGORITHM, nullptr, 0) == 0) {
        if (BCryptImportKeyPair(hAlg, nullptr, BCRYPT_RSAPUBLIC_BLOB, &hKey,
                                blob.data(), static_cast<ULONG>(blob.size()), 0) == 0) {
            BCRYPT_OAEP_PADDING_INFO oaep{};
            oaep.pszAlgId = BCRYPT_SHA256_ALGORITHM;
            oaep.pbLabel = nullptr;
            oaep.cbLabel = 0;

            ULONG cipherLen = 0;
            if (BCryptEncrypt(hKey,
                              reinterpret_cast<PUCHAR>(const_cast<char*>(plaintext.data())),
                              static_cast<ULONG>(plaintext.size()),
                              &oaep, nullptr, 0, nullptr, 0, &cipherLen, BCRYPT_PAD_OAEP) == 0 &&
                cipherLen > 0) {
                std::vector<uint8_t> cipher(cipherLen);
                ULONG written = 0;
                if (BCryptEncrypt(hKey,
                                  reinterpret_cast<PUCHAR>(const_cast<char*>(plaintext.data())),
                                  static_cast<ULONG>(plaintext.size()),
                                  &oaep, nullptr, 0, cipher.data(), cipherLen, &written,
                                  BCRYPT_PAD_OAEP) == 0) {
                    outBase64Cipher = Base64Encode(cipher.data(), written);
                    ok = !outBase64Cipher.empty();
                }
            }
            BCryptDestroyKey(hKey);
        }
        BCryptCloseAlgorithmProvider(hAlg, 0);
    }

    return ok;
}

std::string OopzCrypto::GetBuiltinWebSigningKeyPem() {
    return UnpackXorBase64(kPackedWebSigningKeyB64);
}

std::string OopzCrypto::GetBuiltinPasswordModulusB64Url() {
    return UnpackXorBase64(kPackedPasswordModulusB64);
}

} // namespace oopz
