// TETL — models/ChainRecord.cpp
#include "models/ChainRecord.h"

#include "services/HashManager.h"
#include "util/Hex.h"

#include <sstream>
#include <stdexcept>

namespace tetl {

namespace {
constexpr char kSep = '\x1F';
} // namespace

EncryptedFieldsEnvelope encryptFields(const std::string& name,
                                      const std::string& description,
                                      const EncryptionManager& crypto) {
    // format: name \x1F description  (input validation guarantees neither
    // field contains \x1F, so this split is unambiguous)
    std::string plaintext = name + kSep + description;
    Ciphertext c = crypto.encrypt(plaintext);
    EncryptedFieldsEnvelope env;
    env.nonce = std::move(c.nonce);
    env.tag = std::move(c.tag);
    env.data = std::move(c.data);
    return env;
}

void decryptFields(const EncryptedFieldsEnvelope& env,
                   const EncryptionManager& crypto,
                   std::string& nameOut,
                   std::string& descriptionOut) {
    Ciphertext c;
    c.nonce = env.nonce;
    c.tag = env.tag;
    c.data = env.data;
    std::string plaintext = crypto.decrypt(c); // throws on tamper/wrong key
    std::size_t sep = plaintext.find(kSep);
    if (sep == std::string::npos) {
        throw std::runtime_error("decryption produced malformed payload");
    }
    nameOut = plaintext.substr(0, sep);
    descriptionOut = plaintext.substr(sep + 1);
}

bool ChainRecord::operator==(const ChainRecord& other) const noexcept {
    return seq == other.seq && txnId == other.txnId && type == other.type &&
           amount.paise == other.amount.paise && encNonce == other.encNonce &&
           encTag == other.encTag && encData == other.encData &&
           previousHash == other.previousHash && hash == other.hash &&
           createdAtIso == other.createdAtIso && isSample == other.isSample &&
           legacySource == other.legacySource;
}

// NOTE on `seq`: the record hash deliberately EXCLUDES the DB sequence
// number — the hash must be computed before the DB assigns the rowid, and
// record/chain POSITION is authenticated by (a) the previousHash link from
// the successor record and (b) the trusted checkpoint (lastSeq). Including
// seq would authenticate row placement twice and create a chicken/egg
// problem between rowid and hash.
std::string canonicalStoredString(const ChainRecord& rec) {
    std::ostringstream ss;
    ss << "TETL-REC-v1" << kSep
       << rec.txnId << kSep
       << transactionTypeName(rec.type) << kSep
       << rec.amount.paise << kSep
       << base64Encode(rec.encNonce) << kSep
       << base64Encode(rec.encTag) << kSep
       << base64Encode(rec.encData) << kSep
       << rec.createdAtIso;
    return ss.str();
}

std::string chainHashInput(const ChainRecord& rec) {
    return canonicalStoredString(rec) + kSep + rec.previousHash;
}

std::string calculateRecordHash(const ChainRecord& rec, const HashManager& hasher) {
    return hasher.generateHash(chainHashInput(rec));
}

} // namespace tetl
