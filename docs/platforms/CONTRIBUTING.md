# Adding a platform to GMTP

This guide says what to do when GMTP gains a new operating system or a new strategy on an existing one. It follows the multi-OS layout proposed in [#60](https://github.com/leandromsales/gmtp/issues/60); when that ADR (`docs/architecture/multi-os.md`) is merged, it is the authority and this guide is aligned with it.

## 1. Decide the strategy first

1. Read the GMTP OS support study referenced by the epic ([#58](https://github.com/leandromsales/gmtp/issues/58)) and the existing rows of the [support matrix](README.md).
2. Prefer the portable route: the shared core plus GMTP over UDP ([#62](https://github.com/leandromsales/gmtp/issues/62)) through `lib/libgmtp/`. A kernel or driver port needs a written reason (performance, relay role, wire compatibility with IP-protocol GMTP).
3. If a mechanism is evaluated and rejected, record it under `docs/decisions/` with evidence and the conditions that would reopen it, and add an **Excluded** row to the matrix.

## 2. What goes into `core/` and what goes into `os/<os>/`

| Goes into `core/` (portable) | Goes into `os/<os>/<strategy>/` (platform glue) |
| --- | --- |
| Wire codec, packet formats, option parsing | Socket or driver registration with the OS |
| Connection state machine, timers expressed through the HAL | Timer, clock, lock, allocator and RNG back-ends of the HAL |
| MCC and UCC congestion control | Packet I/O: raw IP, UDP, NDIS/WFP/WSK, netfilter, pfil, NWProtocolFramer |
| Relay (GMTP-Inter) decision logic | On-path packet hooks that feed the relay logic |
| Pure helpers (hashing, sequence arithmetic) | Packaging, installers, service and manifest files |

Rules of thumb:

1. If a file needs an OS header (`<linux/...>`, `<windows.h>`, `<sys/...>`, Zephyr headers), it does not belong in `core/`.
2. If two ports would contain the same logic, that logic belongs in `core/` behind a HAL call.
3. `core/` follows the language level, error model and forbidden-include list fixed by the ADR; CI enforces them (#60, #68).
4. Do not move or rename existing `gmtp/`, `app/`, `linux/` or `site/` files except in a migration PR for that part.

## 3. Checklist for a new platform

1. Issue opened with milestone, owner, scope and acceptance criteria, linked from the epic.
2. Code under `os/<os>/<strategy>/`, building in CI ([#68](https://github.com/leandromsales/gmtp/issues/68)) with no paid runners unless Leandro approved the cost.
3. Platform document `docs/platforms/<os>.md` created from [`TEMPLATE.md`](TEMPLATE.md), with every section filled or marked "Not applicable".
4. Row added or updated in [`README.md`](README.md) in the same PR, and the new document added to `nav` in `mkdocs.yml` (a CI step fails on documents under `docs/platforms`, `docs/decisions`, `docs/architecture` and `docs/spec` that are missing from the nav).
5. GStreamer demo and interoperability test against at least one other GMTP implementation, or a stated reason why not yet.
6. `mkdocs build --strict` and the link check pass locally and in CI (see below).
7. No secrets, keys or certificates in Git; `gitleaks detect --no-banner --redact` is clean before every push.

## 4. Building and checking the documentation locally

```sh
python3 -m venv .venv-docs
. .venv-docs/bin/activate
pip install -r docs/requirements.txt -c docs/constraints.txt
mkdocs build --strict          # output in ./site-build (gitignored)
mkdocs serve                   # preview on http://127.0.0.1:8000
lychee --config lychee.toml 'docs/**/*.md'   # same command as CI
python3 .github/scripts/check-docs-nav.py     # fails on documents missing from the nav
```

The same checks run in `.github/workflows/docs.yml` on every pull request that touches documentation.

Markdown style is not enforced by a linter; the mechanical gates are the strict build, the link check and the nav check. A non-blocking linter may be added later.

## 5. Writing rules

1. English only in documents, code and commit messages.
2. Real, checked sources only; a claim without a source is marked [assessment] or removed.
3. Measured numbers carry their set-up and commit; never invent results.
4. Times and dates in documents use ISO 8601; state the time zone.
