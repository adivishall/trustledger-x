// ===========================================================================
// tlx-verify — INDEPENDENT evidence verification utility for auditors.
//
// Links only tlx_foundation (crypto + JSON + domain types). It has no SQLite,
// no network, no server code and no access to the organisation's database:
// everything it concludes comes from the package and the keys YOU pin.
//
//   tlx-verify evidence.json --witness-key <hex> --org-key <hex>
//   tlx-verify evidence.json --json            (machine-readable report)
//
// Exit codes: 0 VERIFIED, 2 VERIFIED_UNPINNED (crypto OK, keys not pinned),
//             1 FAILED, 64 usage error.
// ===========================================================================
#include "tlx/crypto/Evidence.h"

#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

int main(int argc, char** argv) {
    if (argc < 2 || std::string(argv[1]) == "--help") {
        std::cerr << "usage: tlx-verify <evidence.json> [--witness-key HEX]... [--org-key HEX]... [--json] [--out FILE]\n";
        return 64;
    }
    tlx::EvidenceTrustAnchors anchors;
    bool json = false;
    std::string outPath;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--json") json = true;
        else if (a == "--witness-key" && i + 1 < argc) anchors.witnessKeys.insert(argv[++i]);
        else if (a == "--org-key" && i + 1 < argc) anchors.organizationKeys.insert(argv[++i]);
        else if (a == "--out" && i + 1 < argc) outPath = argv[++i];
        else {
            std::cerr << "unknown argument: " << a << "\n";
            return 64;
        }
    }
    std::ifstream in(argv[1], std::ios::binary);
    if (!in) {
        std::cerr << "cannot read " << argv[1] << "\n";
        return 64;
    }
    const std::string pkg((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const tlx::EvidenceReport report = tlx::EvidenceVerifier::verify(pkg, anchors);
    const std::string text = json ? report.toJson() + "\n" : report.toText();
    if (!outPath.empty()) {
        std::ofstream(outPath, std::ios::trunc) << text;
        std::cout << report.status << " — report written to " << outPath << "\n";
    } else {
        std::cout << text;
    }
    if (report.status == "VERIFIED") return 0;
    if (report.status == "VERIFIED_UNPINNED") return 2;
    return 1;
}
