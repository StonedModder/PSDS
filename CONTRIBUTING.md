# Contributing

One change per pull request. Name the task ID from the wiki when there is one. Keep the matching design note, tests and `PROGRESS.md` in the same change when the milestone moves.

## Branch and commit

- Branch from the current default branch. Prefer `task/<id>-short-name` or `fix/<area>-short-name`.
- Commits describe the outcome, not the debugging path. Example: `debug: restore playback on disconnect`.
- Do not rewrite public history. Do not force-push shared branches.
- Do not commit generated game code, build products under `build/`, or anything listed in `.gitignore`.

## Tests

Run what you touched, then the nearest suite:

```sh
make setup
make test-debug    # debugger / protocol
make test          # all host suites
make lint
```

Host fixture rebuild when `native/debug` or `fixtures/two_screens` changes:

```sh
make -C native/debug
```

A PR that changes behavior needs a failing test first, or an explicit exclusion with reason in the matching wiki note. Do not close a checklist box without evidence for that exact case.

## Evidence

- Record build revision, case, environment, observed result and limits.
- Keep raw logs, captures, dumps and device identifiers local.
- Host pass ≠ PS5 pass ≠ GamePad pass. Use the tiers in [wiki/03-Evidence.md](wiki/03-Evidence.md).
- Update `PROGRESS.md` and the affected wiki page together when status changes.
- Never infer playability from package presence, registration, a screenshot or a startup message.

## Private files — never

Do not add, paste or publish:

- Games, updates, DLC, RomFS/ExeFS dumps, saves
- Keys, tickets, certificates, `.env`, credentials
- Console packages, personal title IDs, device or network identifiers
- Unredacted logs, captures or paths that identify a user or dump location

Preflight and CLI must not print paths, file names, game IDs or digests. Put private material under ignored trees (`local/`, `private/`, `dumps/`, `keys/`, `saves/`, `captures/`).

## Scope of a PR

| Allowed in one PR | Split instead |
| --- | --- |
| One behavior + its tests + docs for that behavior | Unrelated refactors |
| Protocol field change across client, server and fixture | Protocol change without updating all three |
| Wiki correction tied to the code change | Bulk wiki renames mixed with code |

Hardware sessions: one person controls the console at a time. Attach a real build only through a private loopback forward (`--build` required; `--control` for playback and input).

## Docs ownership

| File | Role |
| --- | --- |
| `README.md` | Front page and status |
| `PLAN.md` | Implementation steps |
| `PROGRESS.md` | Current milestone |
| `docs/ARCHITECTURE.md` | Component boundaries |
| `docs/REPO-LAYOUT.md` | Directory map |
| `wiki/` | Detailed design and checklists |

Player-facing claims stay out of the UI and README until the named hardware check passes.
