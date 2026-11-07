#pragma once
// ===========================================================================
// TrustLedger X — services/EvidenceService.h
//
// Builds "tlx-evidence/1" packages (see crypto/Evidence.h for the format and
// the verifier). FILE HANDLING: packages can be written to disk with an
// atomic rename (write temp file, fsync via close, rename) so a crash never
// leaves a half-written package that looks complete.
//
// Batch verification of many packages runs on the ThreadPool — packages are
// independent, so this is embarrassingly parallel.
// ===========================================================================

#include <string>
#include <vector>

#include "tlx/core/Concurrency.h"
#include "tlx/crypto/Crypto.h"
#include "tlx/crypto/Evidence.h"

namespace tlx {

class Store;
class Clock;
class TransactionFactory;
class WitnessCoordinator;

class EvidenceService {
public:
    EvidenceService(Store& store, const Clock& clock, const TransactionFactory& factory,
                    WitnessCoordinator* witnesses, const crypto::Ed25519KeyPair& orgKey, std::string orgName);

    // Builds the package JSON. If no witnessed checkpoint covers the
    // transaction's events yet, a new checkpoint is requested first.
    std::string exportPackage(const std::string& txnId, const std::string& exportedBy);
    std::string exportToFile(const std::string& txnId, const std::string& exportedBy, const std::string& directory);

    EvidenceTrustAnchors defaultAnchors() const;   // this deployment's own pinned keys
    std::vector<EvidenceReport> verifyBatch(const std::vector<std::string>& packages, const EvidenceTrustAnchors& anchors,
                                            ThreadPool& pool) const;

private:
    Store& m_store;
    const Clock& m_clock;
    const TransactionFactory& m_factory;
    WitnessCoordinator* m_witnesses;
    const crypto::Ed25519KeyPair& m_orgKey;
    std::string m_orgName;
};

} // namespace tlx
