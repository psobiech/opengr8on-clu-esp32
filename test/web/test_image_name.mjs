// web/image_name.js: firmware file names opengr8on-{device}-{clu|gate}[-{variant}]-{NxRy}[-{version}][-ota|-full].bin.
// Run: node test/web/test_image_name.mjs
import { otaImageName, parseImageName } from "../../web/image_name.js";

let failures = 0;
const check = (name, ok) => {
  console.log(`${ok ? "ok  " : "FAIL"} ${name}`);
  if (!ok) failures++;
};
const same = (actual, expected) => JSON.stringify(actual) === JSON.stringify(expected);

check("release CLU image", same(parseImageName("opengr8on-waveshare-esp32-s3-rs485-can-clu-tfbus-N16R8-v0.1.0.bin"),
  { device: "waveshare-esp32-s3-rs485-can", type: "clu", variant: "tfbus", memory: "N16R8", version: "v0.1.0", ota: false }));
check("release MySensors OTA image, prerelease tag",
  same(parseImageName("opengr8on-kincony-f8-clu-mysensors-N16R8-v0.2.0-alpha-ota.bin"),
    { device: "kincony-f8", type: "clu", variant: "mysensors", memory: "N16R8", version: "v0.2.0-alpha", ota: true }));
check("release GATE image: no bus", same(parseImageName("opengr8on-custom-esp32s3-gate-N8R8-v0.1.0.bin"),
  { device: "custom-esp32s3", type: "gate", variant: null, memory: "N8R8", version: "v0.1.0", ota: false }));
check("release GATE image of a named board", same(parseImageName("opengr8on-waveshare-esp32-s3-eth-gate-N16R8-v0.1.0-ota.bin"),
  { device: "waveshare-esp32-s3-eth", type: "gate", variant: null, memory: "N16R8", version: "v0.1.0", ota: true }));
check("release GATE image: device name ending in a number, two-digit PSRAM",
  same(parseImageName("opengr8on-esp32-s31-function-coreboard-1-gate-N16R16-v0.1.0.bin"),
    { device: "esp32-s31-function-coreboard-1", type: "gate", variant: null, memory: "N16R16", version: "v0.1.0", ota: false }));
check("release GATE ALARM image", same(parseImageName("opengr8on-custom-esp32s3-gate-alarm-N16R8-v0.1.0.bin"),
  { device: "custom-esp32s3", type: "gate", variant: "alarm", memory: "N16R8", version: "v0.1.0", ota: false }));
check("GATE ALARM CI artifact: -ota, no version", same(parseImageName("opengr8on-custom-esp32s3-gate-alarm-N16R8-ota.bin"),
  { device: "custom-esp32s3", type: "gate", variant: "alarm", memory: "N16R8", version: null, ota: true }));
check("device name containing gate", same(parseImageName("opengr8on-grenton-gate-clu-tfbus-N4R8-v1.bin"),
  { device: "grenton-gate", type: "clu", variant: "tfbus", memory: "N4R8", version: "v1", ota: false }));
check("CI artifact: -full, no version", same(parseImageName("opengr8on-kincony-kc868-a8v3-clu-tfbus-N16R8-full.bin"),
  { device: "kincony-kc868-a8v3", type: "clu", variant: "tfbus", memory: "N16R8", version: null, ota: false }));
check("CI artifact: -ota, no version", same(parseImageName("opengr8on-custom-esp32s3-gate-N4R2-ota.bin"),
  { device: "custom-esp32s3", type: "gate", variant: null, memory: "N4R2", version: null, ota: true }));
check("old name: not in the format", parseImageName("opengr8on-clu-waveshare-v0.0.3.bin") === null);
check("build output: not in the format", parseImageName("opengr8on_clu_esp32.bin") === null);

check("OTA name of a release image", otaImageName("opengr8on-kincony-f8-clu-tfbus-N16R8-v0.1.0.bin") ===
  "opengr8on-kincony-f8-clu-tfbus-N16R8-v0.1.0-ota.bin");
check("OTA name of a CI artifact", otaImageName("opengr8on-custom-esp32s3-gate-N16R8-full.bin") ===
  "opengr8on-custom-esp32s3-gate-N16R8-ota.bin");

console.log(`\n${failures ? "FAILED" : "PASSED"} (${failures} failures)`);
process.exit(failures ? 1 : 0);
