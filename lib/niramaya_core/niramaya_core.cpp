#include "niramaya_core.h"

#include <cstring>

namespace niramaya {
namespace {

const uint32_t K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be,
    0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa,
    0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85,
    0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
    0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f,
    0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

inline uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

struct Sha256 {
  uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  uint8_t buf[64];
  size_t buflen = 0;
  uint64_t total = 0;

  void block(const uint8_t* p) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[i * 4] << 24 | (uint32_t)p[i * 4 + 1] << 16 | (uint32_t)p[i * 4 + 2] << 8 | p[i * 4 + 3];
    for (int i = 16; i < 64; i++) {
      uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
      uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; i++) {
      uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25), ch = (e & f) ^ (~e & g), t1 = hh + S1 + ch + K[i] + w[i];
      uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22), mj = (a & b) ^ (a & c) ^ (b & c), t2 = S0 + mj;
      hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
  }

  void update(const uint8_t* data, size_t len) {
    total += len;
    while (len > 0) {
      size_t n = 64 - buflen < len ? 64 - buflen : len;
      std::memcpy(buf + buflen, data, n);
      buflen += n; data += n; len -= n;
      if (buflen == 64) { block(buf); buflen = 0; }
    }
  }

  void finish(uint8_t out[32]) {
    uint64_t bits = total * 8;
    uint8_t pad = 0x80;
    update(&pad, 1);
    uint8_t zero = 0;
    while (buflen != 56) update(&zero, 1);
    uint8_t len[8];
    for (int i = 0; i < 8; i++) len[i] = (uint8_t)(bits >> (56 - 8 * i));
    update(len, 8);
    for (int i = 0; i < 8; i++) { out[i * 4] = h[i] >> 24; out[i * 4 + 1] = h[i] >> 16; out[i * 4 + 2] = h[i] >> 8; out[i * 4 + 3] = h[i]; }
  }
};

void sha256(const uint8_t* d, size_t n, uint8_t out[32]) { Sha256 s; s.update(d, n); s.finish(out); }

}  // namespace

std::string toHex(const uint8_t* data, size_t len) {
  static const char* hex = "0123456789abcdef";
  std::string s;
  s.reserve(len * 2);
  for (size_t i = 0; i < len; i++) { s += hex[data[i] >> 4]; s += hex[data[i] & 15]; }
  return s;
}

std::string sha256Hex(const uint8_t* data, size_t len) { uint8_t o[32]; sha256(data, len, o); return toHex(o, 32); }

std::string hmacSha256Hex(const std::string& key, const std::string& message) {
  uint8_t k[64] = {0};
  if (key.size() > 64) sha256(reinterpret_cast<const uint8_t*>(key.data()), key.size(), k);
  else std::memcpy(k, key.data(), key.size());
  uint8_t ipad[64], opad[64];
  for (int i = 0; i < 64; i++) { ipad[i] = k[i] ^ 0x36; opad[i] = k[i] ^ 0x5c; }
  uint8_t inner[32];
  { Sha256 s; s.update(ipad, 64); s.update(reinterpret_cast<const uint8_t*>(message.data()), message.size()); s.finish(inner); }
  uint8_t out[32];
  { Sha256 s; s.update(opad, 64); s.update(inner, 32); s.finish(out); }
  return toHex(out, 32);
}

std::string signingString(const std::string& method, const std::string& pathWithQuery, const std::string& timestamp,
                          const std::string& nonce, const std::string& bodySha256Hex) {
  return method + "\n" + pathWithQuery + "\n" + timestamp + "\n" + nonce + "\n" + bodySha256Hex;
}

std::string sign(const std::string& secret, const std::string& method, const std::string& pathWithQuery, const std::string& timestamp,
                 const std::string& nonce, const uint8_t* body, size_t bodyLen) {
  return hmacSha256Hex(secret, signingString(method, pathWithQuery, timestamp, nonce, sha256Hex(body, bodyLen)));
}

bool validQr(const std::string& s) {
  // current form: NP1: and 10 characters from A to Z and 2 to 9 without 0, O, 1, I (14 characters, QR version 1)
  if (s.size() == 14 && s.compare(0, 4, "NP1:") == 0) {
    for (size_t i = 4; i < s.size(); i++) { char c = s[i]; if (!(((c >= 'A' && c <= 'Z') && c != 'O' && c != 'I') || (c >= '2' && c <= '9'))) return false; }
    return true;
  }
  // older: NQ: and 24 base32 characters (A to Z, 2 to 7)
  if (s.size() == 27 && s.compare(0, 3, "NQ:") == 0) {
    for (size_t i = 3; i < s.size(); i++) { char c = s[i]; if (!((c >= 'A' && c <= 'Z') || (c >= '2' && c <= '7'))) return false; }
    return true;
  }
  static const char prefix[] = "niramaya:patient:";
  const size_t p = sizeof(prefix) - 1;
  if (s.size() < p + 32 || s.size() > p + 128 || s.compare(0, p, prefix) != 0) return false;
  for (size_t i = p; i < s.size(); i++) {
    char c = s[i];
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
  }
  return true;
}

}  // namespace niramaya
