# Capstone Lab Monitor

A small lab monitor for the M5Stack StickS3 K150. Start with the included demo data. On an authorized Ubuntu lab account, the server tools can read local host metrics, registered services and visible service start history.

## Get started

Install Git and Claude Code on your computer and sign in to Claude Code. In a terminal, run the following from the folder where you keep projects.

```sh
git clone https://github.com/patjlong/Capstone-Lab-Monitor.git
cd Capstone-Lab-Monitor
claude
```

Inside Claude Code, type either command. The skills are included in the checkout. [Public repository](https://github.com/patjlong/Capstone-Lab-Monitor) · [Claude Code skills](https://code.claude.com/docs/en/skills)

| What you want to do | What to type |
| --- | --- |
| Set up next semester’s teams and services | [`/semester-rollover`](.claude/skills/semester-rollover/SKILL.md) |
| Maintain, update or recover the monitor | [`/sticks3-maintenance`](.claude/skills/sticks3-maintenance/SKILL.md) |

Claude Code can inspect this checkout and run approved commands on the computer where it runs. USB work requires the StickS3 to be connected and visible to that computer, plus the proper tools and operator approval. A remote Claude Code session needs its own access to the device.

If you use regular Claude in a browser, open the relevant skill above and paste its text with this prompt. Use the public examples. The browser chat can explain the steps and review sanitized results. Run local commands and USB steps yourself.

> Help me with this lab monitor guide. Start with the demo data and walk me through one step at a time. Tell me what I should see before moving on. I’ll keep my roster, network settings and device backups on my computer.

## Try it first

With Python 3.10 or newer, run from the checkout. Use `python` on Windows if that is your Python launcher.

```sh
python3 -B collector/collector.py --sample mixed
python3 -B collector/collector.py --sample unavailable
```

These examples print the same invented readings every time. To check your own semester registry, follow the [server guide](SERVER.md) on the authorized Ubuntu account and pass the path to your private candidate file with `--registry`. It links to [snapshot collection](collector/README.md), [start history](start-history/README.md) and [the optional sampler](sampler/README.md).

Keep real semester settings, generated data and board recovery files in a private directory outside this checkout. The firmware guide expects the corrected release under `firmware/` and gives the checks to do before writing to the board.
