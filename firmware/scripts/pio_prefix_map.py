"""Pre-build PlatformIO script to strip private host/workspace paths from binaries."""

from pathlib import Path

Import("env")

project_dir = Path(env["PROJECT_DIR"]).resolve()
pio_pkgs = Path(env.PioPlatform().get_dir()).resolve().parent
home_dir = Path.home().resolve()

mappings = [
    (project_dir, "lough-lab-monitor"),
    (pio_pkgs, "pio/packages"),
    (home_dir, "buildhome"),
]

flags = []
seen = set()

for src_path, dst_name in mappings:
    variants = {
        str(src_path),
        src_path.as_posix(),
    }
    # Add lowercase/uppercase Windows drive letter variants if applicable
    for v in list(variants):
        if len(v) >= 2 and v[1] == ":":
            variants.add(v[0].lower() + v[1:])
            variants.add(v[0].upper() + v[1:])
    for v in sorted(variants):
        for flag_name in ("-ffile-prefix-map", "-fmacro-prefix-map", "-fdebug-prefix-map"):
            arg = f"{flag_name}={v}={dst_name}"
            if arg not in seen:
                seen.add(arg)
                flags.append(arg)

env.Append(CCFLAGS=flags)
