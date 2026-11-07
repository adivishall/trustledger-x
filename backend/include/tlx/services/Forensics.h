#pragma once
// ===========================================================================
// TrustLedger X — services/Forensics.h
//
// Forensic investigation + CONTROLLED tamper simulation.
//
// Safety design (requirement: never attack real financial records):
//   * Every simulation builds a brand-new, disposable SANDBOX platform in
//     <dataDir>/sandbox/<incident-id>/ with its own database, keys and
//     witness, seeds synthetic data through the real engine, and attacks
//     only that sandbox's files. The live database is never opened for
//     writing by this class.
//   * The resulting Incident (findings, timeline, evidence strength) is
//     stored in the live database marked sandbox=true.
//
// What an Incident does NOT claim: who the attacker was. It reports what was
// changed, where, how it was detected, and how strong the evidence is.
// ===========================================================================

#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "tlx/core/Paged.h"
#include "tlx/services/Records.h"

namespace tlx {

class Platform;

struct AttackDescriptor {
    std::string id;
    std::string title;
    std::string description;
    std::string expectedDetection;
};

class ForensicLab {
public:
    ForensicLab(Platform& live, std::string sandboxRoot);

    static const std::vector<AttackDescriptor>& catalog();

    Incident simulate(const std::string& attackType, const std::string& actorId);
    // Runs a full verification of the LIVE ledger and opens an incident if
    // anything is wrong (no modification of live data).
    std::optional<Incident> investigateLive(const std::string& actorId);

    PagedResult<Incident> incidents(PageRequest page, const std::string& status, const std::string& scope) const;
    std::optional<Incident> incident(const std::string& id) const;
    Incident close(const std::string& id, const std::string& actorId, const std::string& note);
    std::string markdownReport(const std::string& id) const;

private:
    Incident buildIncident(const VerificationRun& run, const std::string& attackType, bool sandbox,
                           const std::vector<TimelineEntry>& timeline, const std::string& reproduction) const;

    Platform& m_live;
    std::string m_sandboxRoot;
    mutable DocumentRepository<Incident> m_incidents;
};

} // namespace tlx
