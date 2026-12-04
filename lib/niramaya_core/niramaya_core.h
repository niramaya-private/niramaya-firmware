// Pure C++ (no Arduino): the rules of the device protocol, so they can be built and compared on a computer.
// Contract: niramaya-docs skill device-protocol. Signature = hex HMAC-SHA256(secret, METHOD \n PATH_WITH_QUERY \n TS \n NONCE \n sha256hex(body)).
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

namespace niramaya {

std::string toHex(const uint8_t* data, size_t len);
std::string sha256Hex(const uint8_t* data, size_t len);
std::string hmacSha256Hex(const std::string& key, const std::string& message);

std::string signingString(const std::string& method, const std::string& pathWithQuery, const std::string& timestamp,
                          const std::string& nonce, const std::string& bodySha256Hex);

std::string sign(const std::string& secret, const std::string& method, const std::string& pathWithQuery,
                 const std::string& timestamp, const std::string& nonce, const uint8_t* body, size_t bodyLen);

// "NP1:" plus 10 characters (current), "NQ:" plus 24 base32 characters, or "niramaya:patient:" plus 32 to 128 URL safe characters (older).
// Anything else is not ours, so it is ignored.
bool validQr(const std::string& s);

}  // namespace niramaya
