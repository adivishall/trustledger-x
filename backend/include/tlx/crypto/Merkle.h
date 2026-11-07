#pragma once
// ===========================================================================
// TrustLedger X — crypto/Merkle.h
//
// RFC 9162 (Certificate Transparency v2) Merkle tree over the event-hash
// sequence of the ledger chain.
//
//   leaf  = SHA-256(0x00 || eventHashRaw)
//   node  = SHA-256(0x01 || left || right)
//
// Why it is in the system (not decoration):
//   * Inclusion proof   — an evidence package proves ONE transaction's event
//                         is inside a witness-signed checkpoint with
//                         O(log n) hashes, without disclosing the other
//                         events (data minimisation for auditors).
//   * Consistency proof — proves checkpoint #2 (size n) EXTENDS checkpoint
//                         #1 (size m): the first m events were not rewritten.
//                         This is how a witness detects historical rewriting
//                         or database replacement between checkpoints.
//
// These are standard, published constructions (prior art: RFC 6962/9162),
// used here as engineering building blocks — not claimed as invention.
// ===========================================================================

#include <cstdint>
#include <string>
#include <vector>

namespace tlx::crypto {

class MerkleTree {
public:
    // `leafDataHex` are the 64-hex event hashes, in chain order.
    explicit MerkleTree(const std::vector<std::string>& leafDataHex);

    std::size_t size() const noexcept { return m_leaves.size(); }
    std::string rootHex() const;                             // root of all leaves
    std::string rootHex(std::size_t treeSize) const;         // root of first treeSize leaves

    std::vector<std::string> inclusionProof(std::size_t leafIndex, std::size_t treeSize) const;
    std::vector<std::string> consistencyProof(std::size_t firstSize, std::size_t secondSize) const;

    // ---- pure verification (no tree needed; used by the auditor tool) ----
    static std::string leafHashHex(const std::string& leafDataHex);
    static bool verifyInclusion(const std::string& leafDataHex, std::size_t leafIndex, std::size_t treeSize,
                                const std::vector<std::string>& proofHex, const std::string& rootHex) noexcept;
    static bool verifyConsistency(std::size_t firstSize, std::size_t secondSize, const std::string& firstRootHex,
                                  const std::string& secondRootHex,
                                  const std::vector<std::string>& proofHex) noexcept;

private:
    std::string subtreeRoot(std::size_t begin, std::size_t end) const;   // raw
    void path(std::size_t m, std::size_t begin, std::size_t end, std::vector<std::string>& out) const;
    void subproof(std::size_t m, std::size_t begin, std::size_t end, bool complete,
                  std::vector<std::string>& out) const;

    std::vector<std::string> m_leaves;   // raw leaf hashes
};

} // namespace tlx::crypto
