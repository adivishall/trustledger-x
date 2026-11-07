# Contributing

This is a private academic project. Contributions come from the project team.

## Workflow

1. Branch from `main` (`git switch -c feature/<short-name>`).
2. Keep changes focused; update tests and documentation in the same change.
3. Before pushing, run:
   ```bash
   cmake -S backend -B backend/build -DCMAKE_BUILD_TYPE=Debug && cmake --build backend/build -j
   ./backend/build/tlx-tests && ./backend/build/tetl-tests
   npm --prefix frontend ci && npm --prefix frontend test && npm --prefix frontend run typecheck && npm --prefix frontend run build
   python3 scripts/check_doc_links.py
   ```
4. Open a pull request; CI must pass before merging.

## Rules the code base relies on

* **Money is never a floating-point value.** Use `tlx::Money` (integer minor units).
* **Completed financial records are never edited.** Corrections are new compensating transactions.
* **Conflicts are never resolved silently.** They go to an explicit, recorded decision.
* **No secrets in the repository.** Keys are generated at run time under the data directory, which is git-ignored. Never commit `backend/data/`, `*.key`, `*.sqlite*`, `.env` files or `demo-credentials.txt`.
* **Attack simulations run only on disposable data**: in the forensic sandbox, or on an instance explicitly started with `TLX_ALLOW_DEVICE_ATTACK_SIMULATION=1`.
* **Do not overstate guarantees in documentation.** For example, rollback detection requires a witness outside the attacker's control.
* Do not delete or weaken tests to make a build pass.

## Confidentiality

Before publishing anything outside this private repository, including making it public, adding outside collaborators, posting the demo, or putting excerpts in reports, check with the project owner. Some design material is under review and must not be disclosed yet.
