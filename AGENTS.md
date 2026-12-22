# AGENTS.md

`riserbot-backend` is `riserbotd`, the C + Mongoose service on the RiserBot Raspberry Pi CM4, plus the scripts and system rules that set up the Pi.
These rules apply to every contributor, human or AI.

## Read first

- Overview, build and deploy: [README.md](README.md)
- Architecture and specs: [plan](https://the-riser-bot.github.io/riserbot-doc/dev/architecture/) §2–6
- Coding style: [coding style](https://the-riser-bot.github.io/riserbot-doc/contribute/coding-style/)
- Decisions and current status: [changelog](https://the-riser-bot.github.io/riserbot-doc/changelog/)

## Build and test

Linux or WSL:

```bash
cmake -S . -B build && cmake --build build && ctest --test-dir build
```

## Workflow

1. **Understand before implementing.** Read the relevant parts of the [architecture docs](https://the-riser-bot.github.io/riserbot-doc/dev/architecture/); after analysis, give the options for *how* to implement it plus a recommendation.
2. **State the impact.** Check the [changelog](https://the-riser-bot.github.io/riserbot-doc/changelog/) and say which existing parts will change and which features may be affected.
3. **Triage who does it.** The project is also for the contributor to learn, so for every item decide the owner and say so before touching files:
   - **Simple** (about one file and a few lines: reorder a list, swap a constant, change a string; no new behaviour, protocol or hardware): do **not** edit. Give the contributor the file and location, a before/after snippet, how to check it and which doc line to update. Review it when they ask.
   - **Hard** (several files, new behaviour, platform-specific causes, protocol, hardware): the agent assesses impact, gives options and a recommendation, then implements most of it.
   - **Hand back the remainder.** Of a hard item, leave one small, self-contained piece (a doc entry, a small function, a check on real hardware) to the contributor, with the same how-to as a simple item.
   - If the contributor says "just do it" for an item, the agent does it.
4. **Small changes:** reuse existing code; don't add a parallel implementation.
5. **Large changes** (new features, protocol, hardware interfaces): update the docs (riserbot-doc) or the schema first, then implement.
6. **Self-review after implementing:** anything redundant? Does it follow the rules below? Can it be simpler?
7. **Stop on problems.** Report what happened and offer two choices: continue (list the ways and let the contributor pick) or stop for now (commit progress and record the problem).

## Where to change things

- Protocol: only edit schemas in [riserbot-contracts](https://github.com/the-riser-bot/riserbot-contracts), then update the `external/contracts` submodule here. UI, backend and desktop implement from them.
- State is sent as codes; the UI translates them into text.
- Settings and secrets live in `/etc/riserbot/config.json` on the Pi; never put them in code or commits.

## Coding style

Follow [coding style](https://the-riser-bot.github.io/riserbot-doc/contribute/coding-style/): file layout (`.h`/`.c`), naming, formatting, and comments (every source file starts with a flowchart). Update that file, not this one, when a rule changes.

## Ground rules

- Current contracts are the [architecture docs](https://the-riser-bot.github.io/riserbot-doc/dev/architecture/) and riserbot-contracts; the changelog is a record, not requirements.
- List settings that are "stored but not yet effective" and anything not verified on real hardware; don't call them done.
- A commit title is not proof of verification; record results in the commit or PR with the environment (PC / Pi hardware).
- Check licences before adding libraries or assets.
- When behaviour changes, update the matching doc in the same change.
- One commit per finished item when a request has several items.
