"""Unpack the failing #469 payload and vary only identity version and capabilities."""
from pathlib import Path
import re
import sys
from zipfile import ZipFile

network = ["internetClient", "internetClientServer", "privateNetworkClientServer"]
restricted = ["runFullTrust", "broadFileSystemAccess"]
other = ["removableStorage", "codeGeneration"]
names = restricted + other + network


def comparisons():
    yield "all", names
    yield "none", []
    yield "nonnetwork", restricted + other
    yield "network", network
    yield "restricted", restricted
    yield "other", other
    for name in names:
        yield name, [name]
    for name in names:
        yield "without-" + name, [n for n in names if n != name]
    yield "all-again", names
    yield "none-again", []


def main(source, run):
    with ZipFile(source) as z:
        manifest = z.read("AppxManifest.xml").decode("utf-8-sig")
        payload = {name: z.read(name) for name in (
            "GameAudioTest.exe", "SDL2.dll", "Icon.png", "Splash.png",
            "Store.png", "Tile.png", "loop.wav")}
    tags = re.compile(r'<(?:\w+:)?Capability Name="(\w+)"\s*/>')
    if sorted(tags.findall(manifest)) != sorted(names) or 'Version="1.0.4.469"' not in manifest:
        raise ValueError("Unexpected reference manifest")
    for i, (label, keep) in enumerate(comparisons(), start=5):
        path = Path("packages") / f"{i:02}-{label}"
        path.mkdir(parents=True)
        for name, data in payload.items():
            (path / name).write_bytes(data)
        xml = tags.sub(lambda m: m[0] if m[1] in keep else "", manifest)
        if not keep:
            xml = re.sub(r"<Capabilities>\s*</Capabilities>", "", xml)
        xml = xml.replace("1.0.4.469", f"1.0.{i}.{int(run)}")
        (path / "AppxManifest.xml").write_bytes(xml.encode())


if __name__ == "__main__":
    main(*sys.argv[1:])
