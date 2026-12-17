import json
import os
from pathlib import Path
import subprocess
import tempfile
import textwrap
import unittest
import zipfile


ROOT = Path(__file__).resolve().parents[1]


class FirmwareReleaseTests(unittest.TestCase):
    def test_release_assets(self):
        workflow = (ROOT / ".github/workflows/firmware.yml").read_text()
        script = textwrap.dedent(workflow.split("      - name: Assets\n        run: |\n", 1)[1]
                                 .split("      - name: Publish", 1)[0])
        presets_json = (ROOT / "CMakePresets.json").read_text()
        presets = json.loads(presets_json)["configurePresets"]

        def image(preset):
            meta = preset["vendor"]["opengr8on"]
            return "-".join(part for part in (meta["device"], meta["type"], meta.get("variant"), meta["memory"]) if part)

        with tempfile.TemporaryDirectory(dir=ROOT / "test") as directory:
            work = Path(directory)
            (work / "CMakePresets.json").write_text(presets_json)
            for preset in presets:
                name = image(preset)
                artifact = work / "artifacts" / f"opengr8on-{name}"
                artifact.mkdir(parents=True)
                for kind in ("full", "ota"):
                    (artifact / f"opengr8on-{name}-{kind}.bin").write_text(f"{name}:{kind}")
            subprocess.run(["bash", "-c", script], cwd=work, check=True,
                           env={**os.environ, "GITHUB_REF_NAME": "v-test"},
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            assets = work / "assets"
            expected = {}
            for name in ("custom-esp32s3-gate-N16R8", "custom-esp32s3-gate-N8R8",
                         "waveshare-esp32-s3-eth-gate-N16R8", "esp32-s31-function-coreboard-1-gate-N16R16",
                         "custom-esp32s3-gate-alarm-N16R8"):
                expected[f"opengr8on-{name}-v-test.bin"] = f"{name}:full"
                expected[f"opengr8on-{name}-v-test-ota.bin"] = f"{name}:ota"
                expected[f"opengr8on-{name}-v-test.zip"] = {f"firmware/opengr8on-{name}-full.bin": f"{name}:full"}
            for device, buses, with_bin in (("waveshare-esp32-s3-rs485-can", ("tfbus", "mysensors"), True),
                                            ("kincony-f8", ("tfbus", "mysensors"), True),
                                            ("kincony-kc868-a8v3", ("tfbus", "mysensors"), True),
                                            ("grenton-gate", ("tfbus",), False)):
                memory = "N4R8" if device == "grenton-gate" else "N16R8"
                contents = {}
                for bus in buses:
                    name = f"{device}-clu-{bus}-{memory}"
                    contents[f"{bus}/opengr8on-{name}-full.bin"] = f"{name}:full"
                    if with_bin:
                        expected[f"opengr8on-{name}-v-test.bin"] = f"{name}:full"
                        expected[f"opengr8on-{name}-v-test-ota.bin"] = f"{name}:ota"
                expected[f"opengr8on-{device}-clu-{memory}-v-test.zip"] = contents
            self.assertEqual({path.name for path in assets.iterdir()}, set(expected))
            for filename, content in expected.items():
                if isinstance(content, str):
                    self.assertEqual((assets / filename).read_text(), content, filename)
                    continue
                with zipfile.ZipFile(assets / filename) as archive:
                    top_dirs = {entry.split("/", 1)[0] for entry in archive.namelist()}
                    self.assertEqual(top_dirs, {entry.split("/", 1)[0] for entry in content}, filename)
                    for entry, entry_content in content.items():
                        self.assertEqual(archive.read(entry).decode(), entry_content, f"{filename}: {entry}")

if __name__ == "__main__":
    unittest.main()