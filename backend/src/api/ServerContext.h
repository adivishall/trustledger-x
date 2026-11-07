#pragma once
// TETL — api/ServerContext.h
//
// Bundle of the singleton service objects shared by all route handlers.
// Constructed once in the server main().
#include "repositories/AuditRepository.h"
#include "repositories/Database.h"
#include "repositories/TransactionRepository.h"
#include "services/AnalyticsService.h"
#include "services/EncryptionManager.h"
#include "services/HashManager.h"
#include "services/IntegrityService.h"
#include "services/LegacyImporter.h"
#include "services/TransactionService.h"

#include <string>
#include <mutex>

namespace tetl {

struct ServerContext {
    std::mutex requestMutex;
    Database db;
    const EncryptionManager& crypto;
    HashManager hasher;
    TransactionRepository txns;
    AuditRepository audit;
    TransactionService transactions;
    IntegrityService integrity;
    AnalyticsService analytics;
    std::string openingBalancePaise;   // from env, returned by /api/settings

    ServerContext(Database&& database, const EncryptionManager& cryptoRef,
                  const std::string& dataDir, std::string openingBalance);
};

} // namespace tetl
