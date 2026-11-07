// TrustLedger X — crypto/ChainModel.cpp
#include "tlx/crypto/ChainModel.h"

#include "tlx/crypto/Crypto.h"

#include <sstream>

namespace tlx {

namespace {
constexpr char kUs = '\x1F';
}

std::string ChainEvent::computePayloadHash(const std::string& payload) { return crypto::sha256Hex(payload); }

std::string ChainEvent::computeHash(const ChainEvent& e) {
    std::ostringstream ss;
    ss << "TLX-EVT-v1" << kUs << e.seq << kUs << e.eventId << kUs << e.type << kUs << e.subjectId << kUs
       << e.payloadHash << kUs << e.createdAtMs << kUs << e.prevHash;
    return crypto::sha256Hex(ss.str());
}

std::string Checkpoint::signingMessage() const {
    std::ostringstream ss;
    ss << "TLX-CHECKPOINT-v1|" << treeSize << "|" << headHash << "|" << merkleRoot << "|" << createdAtMs << "|"
       << previousCheckpointHash << "|" << witnessId;
    return ss.str();
}

std::string Checkpoint::computeCheckpointHash() const {
    return crypto::sha256Hex(signingMessage() + "|" + signature);
}

bool Checkpoint::signatureValid() const noexcept {
    return crypto::Ed25519KeyPair::verifyHex(witnessPublicKey, signingMessage(), signature);
}

} // namespace tlx
