---
title: "What counts as tested"
tier: project
status: confirmed
sources:
  - "00-Home.md"
  - "01-Open-Items.md"
  - "40-Tests.md"
updated: 2026-12-15
tags: [ps5, testing]
---

# What counts as tested

Use these labels in test records. A result only applies to the exact code, device and case exercised.

| Tier | What it means |
| --- | --- |
| proposal | A design, test or feature we intend to build. |
| source | A pinned file, documented interface or published release. No local execution implied. |
| host | A repeatable computer test with the inputs and outcome recorded. |
| ps5 | A real native title passed the named check on a stated PS5 configuration. |
| gamepad | A physical WUP-010 passed the named check. State which device sent the stream. |
| integrated | A PS5 and physical GamePad passed together without a computer forwarding the stream. |
| project | Documentation and tracking rules. |

## Closing a task

Keep the box open until the named outcome has evidence. For an upstream-only feature, record **Retained upstream**, the revision and a compatibility check. For a replacement, name the original behavior, replacement and test. Mark a genuine exclusion explicitly, with a reason. An exclusion never becomes working support.

For failures, preserve the last working version. For regressions, reopen the task and remove unsupported claims. Never mix firmware versions or infer usable gameplay from a package, registration, startup message or screenshot.

Note status is separate: **open** is proposed or pending, **confirmed** applies to the stated tier, **refuted** records a disproved claim, and **historical** preserves a superseded reference. A confirmed source review does not certify a port.

[3DS on PS5](00-Home.md) · [[00-Home]]<br>
[Project checklist](01-Open-Items.md) · [[01-Open-Items]]<br>
[Hardware tests](40-Tests.md) · [[40-Tests]]
