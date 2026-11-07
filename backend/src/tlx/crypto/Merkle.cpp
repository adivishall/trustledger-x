// TrustLedger X — crypto/Merkle.cpp  (RFC 9162 §2.1)
#include "tlx/crypto/Merkle.h"

#include "tlx/core/Errors.h"
#include "tlx/crypto/Crypto.h"
#include "util/Hex.h"

namespace tlx::crypto {

namespace {

std::string leafRaw(const std::string& data) { return sha256Raw(std::string(1, '\x00') + data); }
std::string nodeRaw(const std::string& l, const std::string& r) { return sha256Raw(std::string(1, '\x01') + l + r); }

// Largest power of two strictly smaller than n (n >= 2).
std::size_t splitPoint(std::size_t n) {
    std::size_t k = 1;
    while (k << 1 < n) k <<= 1;
    return k;
}

bool lsb(std::size_t v) { return (v & 1U) != 0; }

std::string decodeHash(const std::string& hex) {
    std::string raw = tetl::fromHex(hex);
    if (raw.size() != 32) throw std::invalid_argument("hash must be 32 bytes");
    return raw;
}

} // namespace

MerkleTree::MerkleTree(const std::vector<std::string>& leafDataHex) {
    m_leaves.reserve(leafDataHex.size());
    for (const std::string& h : leafDataHex) m_leaves.push_back(leafRaw(tetl::fromHex(h)));
}

std::string MerkleTree::subtreeRoot(std::size_t begin, std::size_t end) const {
    const std::size_t n = end - begin;
    if (n == 0) return sha256Raw("");
    if (n == 1) return m_leaves[begin];
    const std::size_t k = splitPoint(n);
    return nodeRaw(subtreeRoot(begin, begin + k), subtreeRoot(begin + k, end));
}

std::string MerkleTree::rootHex() const { return rootHex(m_leaves.size()); }

std::string MerkleTree::rootHex(std::size_t treeSize) const {
    if (treeSize > m_leaves.size()) throw ValidationException("Merkle tree size out of range.");
    return tetl::toHex(subtreeRoot(0, treeSize));
}

void MerkleTree::path(std::size_t m, std::size_t begin, std::size_t end, std::vector<std::string>& out) const {
    const std::size_t n = end - begin;
    if (n <= 1) return;
    const std::size_t k = splitPoint(n);
    if (m < k) {
        path(m, begin, begin + k, out);
        out.push_back(subtreeRoot(begin + k, end));
    } else {
        path(m - k, begin + k, end, out);
        out.push_back(subtreeRoot(begin, begin + k));
    }
}

std::vector<std::string> MerkleTree::inclusionProof(std::size_t leafIndex, std::size_t treeSize) const {
    if (treeSize > m_leaves.size() || leafIndex >= treeSize) {
        throw ValidationException("Inclusion proof index/size out of range.");
    }
    std::vector<std::string> raw;
    path(leafIndex, 0, treeSize, raw);
    std::vector<std::string> hex;
    for (const auto& r : raw) hex.push_back(tetl::toHex(r));
    return hex;
}

void MerkleTree::subproof(std::size_t m, std::size_t begin, std::size_t end, bool complete,
                          std::vector<std::string>& out) const {
    const std::size_t n = end - begin;
    if (m == n) {
        if (!complete) out.push_back(subtreeRoot(begin, end));
        return;
    }
    const std::size_t k = splitPoint(n);
    if (m <= k) {
        subproof(m, begin, begin + k, complete, out);
        out.push_back(subtreeRoot(begin + k, end));
    } else {
        subproof(m - k, begin + k, end, false, out);
        out.push_back(subtreeRoot(begin, begin + k));
    }
}

std::vector<std::string> MerkleTree::consistencyProof(std::size_t firstSize, std::size_t secondSize) const {
    if (firstSize == 0 || firstSize > secondSize || secondSize > m_leaves.size()) {
        throw ValidationException("Consistency proof sizes out of range.");
    }
    std::vector<std::string> raw;
    if (firstSize < secondSize) subproof(firstSize, 0, secondSize, true, raw);
    std::vector<std::string> hex;
    for (const auto& r : raw) hex.push_back(tetl::toHex(r));
    return hex;
}

std::string MerkleTree::leafHashHex(const std::string& leafDataHex) {
    return tetl::toHex(leafRaw(tetl::fromHex(leafDataHex)));
}

bool MerkleTree::verifyInclusion(const std::string& leafDataHex, std::size_t leafIndex, std::size_t treeSize,
                                 const std::vector<std::string>& proofHex, const std::string& rootHex) noexcept {
    try {
        if (leafIndex >= treeSize) return false;
        std::size_t fn = leafIndex, sn = treeSize - 1;
        std::string r = leafRaw(tetl::fromHex(leafDataHex));
        for (const std::string& pHex : proofHex) {
            const std::string p = decodeHash(pHex);
            if (sn == 0) return false;
            if (lsb(fn) || fn == sn) {
                r = nodeRaw(p, r);
                if (!lsb(fn)) {
                    while (!lsb(fn) && fn != 0) { fn >>= 1; sn >>= 1; }
                }
            } else {
                r = nodeRaw(r, p);
            }
            fn >>= 1;
            sn >>= 1;
        }
        return sn == 0 && constantTimeEquals(r, decodeHash(rootHex));
    } catch (...) {
        return false;
    }
}

bool MerkleTree::verifyConsistency(std::size_t firstSize, std::size_t secondSize, const std::string& firstRootHex,
                                   const std::string& secondRootHex,
                                   const std::vector<std::string>& proofHex) noexcept {
    try {
        if (firstSize == 0 || firstSize > secondSize) return false;
        if (firstSize == secondSize) return proofHex.empty() && firstRootHex == secondRootHex;
        if (proofHex.empty()) return false;
        std::vector<std::string> path;
        const bool powerOfTwo = (firstSize & (firstSize - 1)) == 0;
        if (powerOfTwo) path.push_back(decodeHash(firstRootHex));
        for (const auto& h : proofHex) path.push_back(decodeHash(h));

        std::size_t fn = firstSize - 1, sn = secondSize - 1;
        while (lsb(fn)) { fn >>= 1; sn >>= 1; }
        std::string fr = path[0], sr = path[0];
        for (std::size_t i = 1; i < path.size(); ++i) {
            const std::string& c = path[i];
            if (sn == 0) return false;
            if (lsb(fn) || fn == sn) {
                fr = nodeRaw(c, fr);
                sr = nodeRaw(c, sr);
                if (!lsb(fn)) {
                    while (!lsb(fn) && fn != 0) { fn >>= 1; sn >>= 1; }
                }
            } else {
                sr = nodeRaw(sr, c);
            }
            fn >>= 1;
            sn >>= 1;
        }
        return sn == 0 && constantTimeEquals(fr, decodeHash(firstRootHex)) &&
               constantTimeEquals(sr, decodeHash(secondRootHex));
    } catch (...) {
        return false;
    }
}

} // namespace tlx::crypto
