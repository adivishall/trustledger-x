// TrustLedger X — services/EvidenceService.cpp
#include "tlx/services/EvidenceService.h"

#include "tlx/core/Clock.h"
#include "tlx/core/Errors.h"
#include "tlx/crypto/Merkle.h"
#include "tlx/domain/TransactionFactory.h"
#include "tlx/services/Witness.h"
#include "tlx/storage/Repositories.h"
#include "tlx/storage/Store.h"

#include <filesystem>
#include <fstream>

namespace tlx {

using tetl::json::Value;
namespace fs = std::filesystem;

EvidenceService::EvidenceService(Store& store, const Clock& clock, const TransactionFactory& factory,
                                 WitnessCoordinator* witnesses, const crypto::Ed25519KeyPair& orgKey,
                                 std::string orgName)
    : m_store(store), m_clock(clock), m_factory(factory), m_witnesses(witnesses), m_orgKey(orgKey),
      m_orgName(std::move(orgName)) {}

std::string EvidenceService::exportPackage(const std::string& txnId, const std::string& exportedBy) {
    TransactionStore txns(m_store, m_factory);
    const auto txn = txns.find(txnId);
    if (!txn) throw NotFoundException("Transaction '" + txnId + "' not found.");
    if (!txn->executedAtMs()) {
        throw ValidationException("Evidence can be exported only for executed transactions (state: " +
                                  std::string(toString(txn->state())) + ").");
    }
    ChainRepository chain(m_store);
    const auto events = chain.forSubject(txnId);
    if (events.empty()) throw IntegrityException("No chain events exist for this transaction.");
    const std::int64_t maxSeq = events.back().seq;

    // Anchor: a witnessed checkpoint covering every included event.
    CheckpointRepository checkpoints(m_store);
    auto cp = checkpoints.covering(maxSeq);
    if (!cp) {
        if (!m_witnesses) throw IntegrityException("No witness is configured; evidence cannot be anchored.");
        const auto cps = m_witnesses->checkpointNow(m_clock.nowMillis());
        cp = cps.front();
    }
    const auto hashes = chain.hashesUpTo(cp->treeSize);
    const crypto::MerkleTree tree(hashes);
    if (tree.rootHex() != cp->merkleRoot) {
        throw IntegrityException("The local chain no longer matches the witnessed checkpoint; refusing to export "
                                 "evidence from an inconsistent ledger. Run a full verification.");
    }

    // ---- sections ----------------------------------------------------------
    Value t = Value::object();
    t.set("id", Value(txn->id()));
    t.set("kind", Value(txn->kindName()));
    t.set("state", Value(toString(txn->state())));
    t.set("version", Value(txn->version()));
    t.set("amountMinor", Value(txn->amount().minorUnits()));
    t.set("currency", Value(currencyCode(txn->amount().currency())));
    t.set("amountDisplay", Value(txn->amount().format()));
    t.set("source", Value(txn->sourceAccountId()));
    t.set("destination", Value(txn->destinationAccountId()));
    t.set("originalTransactionId", Value(txn->originalTransactionId()));
    t.set("createdBy", Value(txn->createdBy()));
    t.set("createdAtMs", Value(txn->createdAtMs()));
    t.set("executedAtMs", Value(*txn->executedAtMs()));
    t.set("canonicalJson", Value(txn->canonicalJson()));
    t.set("digest", Value(txn->digest()));
    t.set("memoDisclosed", Value(false));

    Value approvals = Value::array();
    for (const ApprovalRecord& a : ApprovalRepository(m_store).forTransaction(txnId)) {
        Value o = Value::object();
        o.set("approvalId", Value(a.id));
        o.set("version", Value(a.transactionVersion));
        o.set("digest", Value(a.transactionDigest));
        o.set("approverId", Value(a.approverId));
        o.set("decision", Value(toString(a.decision)));
        o.set("signedAtMs", Value(a.signedAtMs));
        o.set("expiresAtMs", Value(a.expiresAtMs));
        o.set("reasonSha256", Value(crypto::sha256Hex(a.reason)));
        o.set("publicKey", Value(a.publicKeyHex));
        o.set("signature", Value(a.signatureHex));
        approvals.pushBack(std::move(o));
    }

    Value journal = Value::array();
    for (const JournalLine& l : JournalRepository(m_store).forTransaction(txnId)) {
        Value o = Value::object();
        o.set("account", Value(l.accountId));
        o.set("side", Value(toString(l.side)));
        o.set("amountMinor", Value(l.amount.minorUnits()));
        o.set("currency", Value(currencyCode(l.amount.currency())));
        journal.pushBack(std::move(o));
    }

    Value ev = Value::array();
    for (const ChainEvent& e : events) {
        if (e.seq > cp->treeSize) continue;
        Value o = Value::object();
        o.set("seq", Value(e.seq));
        o.set("eventId", Value(e.eventId));
        o.set("type", Value(e.type));
        o.set("subjectId", Value(e.subjectId));
        o.set("payload", Value(e.payload));
        o.set("payloadHash", Value(e.payloadHash));
        o.set("prevHash", Value(e.prevHash));
        o.set("hash", Value(e.hash));
        o.set("createdAtMs", Value(e.createdAtMs));
        Value proof = Value::array();
        for (const auto& p : tree.inclusionProof(static_cast<std::size_t>(e.seq - 1), static_cast<std::size_t>(cp->treeSize))) {
            proof.pushBack(Value(p));
        }
        o.set("merkleProof", std::move(proof));
        ev.pushBack(std::move(o));
    }

    Value c = Value::object();
    c.set("treeSize", Value(cp->treeSize));
    c.set("headHash", Value(cp->headHash));
    c.set("merkleRoot", Value(cp->merkleRoot));
    c.set("createdAtMs", Value(cp->createdAtMs));
    c.set("previousCheckpointHash", Value(cp->previousCheckpointHash));
    c.set("witnessId", Value(cp->witnessId));
    c.set("witnessPublicKey", Value(cp->witnessPublicKey));
    c.set("signature", Value(cp->signature));
    c.set("checkpointHash", Value(cp->checkpointHash));

    // ---- manifest + organization signature ---------------------------------
    Value sections = Value::object();
    sections.set("transaction", Value(crypto::sha256Hex(t.serialize())));
    sections.set("approvals", Value(crypto::sha256Hex(approvals.serialize())));
    sections.set("journal", Value(crypto::sha256Hex(journal.serialize())));
    sections.set("events", Value(crypto::sha256Hex(ev.serialize())));
    sections.set("checkpoint", Value(crypto::sha256Hex(c.serialize())));
    const std::string manifestHash = crypto::sha256Hex(sections.serialize());
    Value manifest = Value::object();
    manifest.set("sections", std::move(sections));
    manifest.set("manifestHash", Value(manifestHash));

    Value sig = Value::object();
    sig.set("algorithm", Value("Ed25519"));
    sig.set("publicKey", Value(m_orgKey.publicKeyHex()));
    sig.set("signature", Value(m_orgKey.signHex("TLX-EVIDENCE-v1|" + manifestHash)));

    Value pkg = Value::object();
    pkg.set("schema", Value(EvidenceVerifier::kSchema));
    pkg.set("organization", Value(m_orgName));
    pkg.set("exportedAtMs", Value(m_clock.nowMillis()));
    pkg.set("exportedBy", Value(exportedBy));
    pkg.set("requiredApprovals", Value(txn->requiredApprovals()));
    pkg.set("transaction", std::move(t));
    pkg.set("approvals", std::move(approvals));
    pkg.set("journal", std::move(journal));
    pkg.set("events", std::move(ev));
    pkg.set("checkpoint", std::move(c));
    pkg.set("manifest", std::move(manifest));
    pkg.set("signature", std::move(sig));
    return pkg.serialize();
}

std::string EvidenceService::exportToFile(const std::string& txnId, const std::string& exportedBy,
                                          const std::string& directory) {
    const std::string json = exportPackage(txnId, exportedBy);
    fs::create_directories(directory);
    const fs::path finalPath = fs::path(directory) / ("evidence-" + txnId + ".json");
    const fs::path tmpPath = finalPath.string() + ".partial";
    {
        std::ofstream out(tmpPath, std::ios::trunc | std::ios::binary);
        if (!out) throw StorageException("Cannot write evidence file in " + directory);
        out << json;
        out.close();
        if (!out) throw StorageException("Writing evidence file failed (disk full?).");
    }
    fs::rename(tmpPath, finalPath);   // atomic on POSIX: readers see all or nothing
    return finalPath.string();
}

EvidenceTrustAnchors EvidenceService::defaultAnchors() const {
    EvidenceTrustAnchors a;
    a.organizationKeys.insert(m_orgKey.publicKeyHex());
    if (m_witnesses) {
        for (const auto& w : m_witnesses->witnesses()) a.witnessKeys.insert(w->publicKeyHex());
    }
    return a;
}

std::vector<EvidenceReport> EvidenceService::verifyBatch(const std::vector<std::string>& packages,
                                                         const EvidenceTrustAnchors& anchors, ThreadPool& pool) const {
    std::vector<std::future<EvidenceReport>> futures;
    futures.reserve(packages.size());
    for (const std::string& p : packages) {
        futures.push_back(pool.submit([&p, &anchors] { return EvidenceVerifier::verify(p, anchors); }));
    }
    std::vector<EvidenceReport> out;
    out.reserve(futures.size());
    for (auto& f : futures) out.push_back(f.get());
    return out;
}

} // namespace tlx
