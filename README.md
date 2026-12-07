# Capstone Lab Monitor

A handheld Star Wars dashboard for capstone instructors, built for the **M5Stack StickS3 K150**. Power it over USB for an offline demonstration. The radar and gauges use invented data until you configure the device to read a trusted lab endpoint.

## Try the stick

Press the front **A** button to move between the seven screens, and hold **A** to switch between the Rebel and Imperial themes. The side **B** button scrolls through whatever the current screen is showing.

| Screen | Short press on B |
| --- | --- |
| GPU | Lightsaber gauges for GPU load, memory, power and temperature, then a history chart, then a diagram of which teams hold GPU memory, then any further GPUs. |
| Teams | For each team: who is online and how much GPU they use, the online account names, observed port ranges, assignment details, then the next team. |
| Units | Step through the registered service, its declared ports, and its full name. |
| Host & Power | Host information, a CPU and RAM history chart, then the stick's power and profile. |
| Radar, CPU or chip temperature | Cycle through Offline Demo and the two Wi-Fi profiles. |

A team member counts as online while they have a login or SSH session on the server, including VS Code Remote-SSH. GPU use is matched to a team through the account that owns each GPU process. The charts hold the last 48 readings the stick received. On the offline demo, every server value is simulated and only the stick's own chip temperature is measured. An unavailable reading shows **N/A**.

Hold **B** to play the local hyperspace reboot simulation.

For a class visit, start with the [field-test guide](field-test/FIELD-TEST.md). It covers the read-only Ubuntu collector, the private team registry, and trusted HTTPS access from each lab network. To update the device later, use the [firmware releases](https://github.com/patjlong/Capstone-Lab-Monitor/releases) and the [device guide](firmware/README.md).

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

Keep real semester settings, generated data and board recovery files in a private directory outside this checkout.
