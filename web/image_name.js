// Release / build file names: opengr8on-{device}-{clu|gate}[-{tfbus|mysensors|alarm}]-{NxRy}[-{version}][-ota|-full].bin
// (the parts come from each preset's vendor.opengr8on in CMakePresets.json; variant: the CLU's RS485
// bus, or the GATE kind: none = GATE HTTP, alarm = GATE ALARM).

export const DEVICES = {
  "waveshare-esp32-s3-rs485-can": "Waveshare ESP32-S3-RS485-CAN",
  "kincony-f8": "KinCony F8",
  "kincony-kc868-a8v3": "KinCony KC868-A8v3",
  "waveshare-esp32-s3-eth": "Waveshare ESP32-S3-ETH",
  "esp32-s31-function-coreboard-1": "ESP32-S31-Function-CoreBoard-1",
  "grenton-gate": "Grenton GATE",
  "custom-esp32s3": "ESP32-S3",
};

const NAME = /^opengr8on-([a-z0-9-]+?)-(clu|gate)(?:-(tfbus|mysensors|alarm))?-(N\d+R\d+)(?:-(?!(?:ota|full)\.bin$)(.+?))?(?:-(ota|full))?\.bin$/i;

/**
 * Split a firmware file name into its parts.
 * @param {string} fileName e.g. "opengr8on-kincony-f8-clu-mysensors-N16R8-v0.1.0-ota.bin"
 * @returns {{device: string, type: string, variant: string|null, memory: string, version: string|null,
 *            ota: boolean}|null} null when the name does not follow the format
 */
export function parseImageName(fileName) {
  const match = NAME.exec(fileName);
  if (!match) return null;
  const [, device, type, variant, memory, version, kind] = match;
  return { device, type: type.toLowerCase(), variant: variant ? variant.toLowerCase() : null, memory,
           version: version || null, ota: (kind || "").toLowerCase() === "ota" };
}

/**
 * Name of the application image (for a network update) that belongs to a full image file.
 * @param {string} fileName full image, e.g. "opengr8on-kincony-f8-clu-tfbus-N16R8-v0.1.0.bin"
 * @returns {string} e.g. "opengr8on-kincony-f8-clu-tfbus-N16R8-v0.1.0-ota.bin"
 */
export function otaImageName(fileName) {
  return fileName.replace(/(-full)?(\.bin)?$/i, "-ota.bin");
}
