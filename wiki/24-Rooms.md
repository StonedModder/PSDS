---
title: "Local play and rooms"
tier: proposal
status: open
sources:
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/NETWORKING.md"
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/tools/wiiu_diagnostics/TRIFORCE_MULTIPLAYER_STATUS.md"
updated: 2026-12-15
tags: [ps5, network]
---

# Local play and rooms

Room play is experimental. The upstream bridge carries 3DS local wireless through compatible rooms, not Nintendo internet services.[64] A local GamePad connection must work with multiplayer off.

## Multiplayer

Room settings, navigation, chat and tests.[13]

- [ ] **N01** Default to off. Verify no room socket, DNS lookup, periodic activity or directory request until enabled. Keep this independent of Stream.
- [ ] **N02** Set up a shared room profile in the builder and edit it from the title. Preserve custom values and unknown fields on migration. Keep account data local.
- [ ] **N03** Test a private LAN room, direct join and an explicitly selected public directory. Validate address, port, nickname, identity, passwords and authorized joins.
- [ ] **N04** Handle missing or invalid directories, oversized results, timeouts and failed credentials. Require secure transport for credentials and never forward them on redirects.
- [ ] **N05** Browse, refresh, search and sort rooms by name, players and measured latency. Test current-game, empty/full and player-count filters.
- [ ] **N06** Measure a room round trip without joining. Test touch scrolling, scrollbar jumps, stick navigation, text input, back and retry.
- [ ] **N07** Join and leave, show members and current games, reconnect and turn wireless off. Back must not disconnect; leaving a room must not disable wireless.
- [ ] **N08** Test UDS discovery, delivery, loss and session termination with two independently observed peers. Verify real in-game progress, not just a joined lobby.
- [ ] **N09** Test Download Play host, child selection, handoff, incompatible editions and session end independently of ordinary rooms.
- [ ] **N10** Send, receive and retain recent messages. Test left, right and off, 15-second expiry, menu suppression and clean borders across every layout.[13]
- [ ] **N11** Keep gameplay running while browsing rooms. Test live chat while the pad streams, then disconnect one link at a time.
- [ ] **N12** Document optional relay hosting and compatible peer versions only after a repeatable join and game session. Do not ship a default community server or credentials without review.
- [ ] **N13** Compare every network default between the builder and the runtime. Upstream sets a different room port in the builder than the runtime uses; a blank or edited address must not publish a mismatched endpoint.[13]

[3DS on PS5](00-Home.md) · [[00-Home]]<br>
[Project checklist](01-Open-Items.md) · [[01-Open-Items]]<br>
[Play and saves](23-Play.md) · [[23-Play]]<br>
[Hardware tests](40-Tests.md) · [[40-Tests]]

## Sources

[13] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/NETWORKING.md

[64] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/tools/wiiu_diagnostics/TRIFORCE_MULTIPLAYER_STATUS.md
