# Capstone Lab Monitor

A handheld Star Wars dashboard for capstone instructors, built for the **M5Stack StickS3 K150**. Power it over USB for an offline demonstration. The radar and gauges use invented data until you configure the device to read a trusted lab endpoint.

## Try the stick

From the radar, press the front **A** button twice to open **Teams**. Short-press the side **B** button to step through the selected team's observed ports, assignment details, and the next team. The screen holds the selection while you read. A range tells you which ports were assigned. An observed listener tells you what the server could see at the time of capture.

Press **A** again for the server CPU temperature, again for the server GPU, and again for the stick's own chip temperature. On the offline demo, the server values are simulated. The stick measures its own chip in degrees Celsius. An unavailable sensor shows **N/A**.

Press **A** to move between the seven screens. Hold **A** to change the theme. The side **B** button follows the screen you are reading.

| Screen | Short press on B |
| --- | --- |
| Teams | Show the next observed port range, team details, or the next team. An empty result reads **NONE** when coverage is complete and **UNKNOWN** when coverage is incomplete. |
| Units | Step through the registered service, its declared ports, and its full name. |
| Host & Power | Switch between host information and the stick’s power and profile. |
| Radar or any temperature | Cycle through Offline Demo and the two Wi-Fi profiles. |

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
