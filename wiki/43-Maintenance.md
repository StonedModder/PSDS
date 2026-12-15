---
title: "Updating this wiki"
tier: project
status: confirmed
sources:
  - "00-Home.md"
  - "03-Evidence.md"
  - "06-Source-Index.md"
  - "07-Document-Map.md"
updated: 2026-12-15
tags: [ps5, project]
---

# Updating this wiki

## With each change

1. Find the existing task ID. Add one only for a new behavior. Keep IDs stable, even when reordering.
2. Update the affected design or workflow in the same change. Describe what the player sees, not the debugging history.
3. Attach reproducible evidence: build revision, case, environment, observed result and limits. Keep raw logs local. Close only the box that passed.
4. Update compatibility and the current status in `PROGRESS.md`. Correct the home page if the next milestone changed. Record invalidated assumptions in the decisions note.
5. Review menu labels, installer, desktop tools, errors and help together. Remove redundant text. Check links, task IDs and public-file exclusions before sharing.

## When a reference changes

Pin the new revision and compare the complete Git trees. Match file paths, modes and blob IDs. For added, removed, moved or changed files, review behavior and tests, not only names. Update the document map for every changed Markdown file. Keep both platforms independent.

Refresh the CSV inventory using the method in the source index. Carry evidence forward only for confirmed unchanged behavior. Match symbols by path, scope and name, then check overloads and changed lines. Reopen dependent checks after changes. Compare the Stream public header against its definitions and checklist, and the builder parser against the option list. No row may silently disappear.

## Review before sharing

- Markdown navigation and Obsidian links must both resolve. Keep filenames unique. Preserve the frontmatter fields and evidence labels.
- Keep one checkbox per testable outcome. Derive counts from checkbox markers, never from manually copied percentages. The index queues track review work, not shipped features.
- Keep source pins, player help and developer tests separate. Do not publish local paths, private projects, game assets, logs, device identifiers or personal settings.
- Use `README.md` for the front page, `PLAN.md` for implementation steps and `PROGRESS.md` for the current milestone. Put verified operating instructions in the wiki only when the feature works.

This is a contributor workflow, not automatic monitoring. Update the wiki with every implementation or upstream change.

[3DS on PS5](00-Home.md) · [[00-Home]]<br>
[What counts as tested](03-Evidence.md) · [[03-Evidence]]<br>
[File and function index](06-Source-Index.md) · [[06-Source-Index]]<br>
[Upstream reading list](07-Document-Map.md) · [[07-Document-Map]]
