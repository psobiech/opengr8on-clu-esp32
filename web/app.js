// opengr8on CLU web flasher: release image (full, from 0x0) + cfg settings image built in the page.
import { ESPLoader, Transport } from "https://unpkg.com/esptool-js@0.7.0/bundle.js";
import { buildCfgImage, parseCfgImage, validate, CFG_OFFSET, CFG_SIZE, KEYS } from "./nvs.js";
import { LANGS, apply, getLang, setLang, t } from "./i18n.js";
import { CONSOLE_BAUD, HttpError, LogView, Monitor, NetMonitor } from "./monitor.js";
import { appImage, appImageLength, basicAuth, cluBase } from "./ota.js";
import { DEVICES, otaImageName, parseImageName } from "./image_name.js";

const $ = (id) => document.getElementById(id);
const BAUD = 460800;
const CHIPS = { 0: "ESP32", 9: "ESP32-S3", 32: "ESP32-S31" }; // esp_image_header_t chip_id
const STORE = "opengr8on-flasher"; // non-secret form fields, per browser

let image = null; // {bytes, chip, parts, name, appOnly}
let fwInfo = null; // last firmware check: {ok, render()} (re-rendered on a language change)

/** Error with a translatable message. */
class UiError extends Error {
  constructor(key, vars) {
    super(t(key, vars));
    this.key = key;
    this.vars = vars;
  }
}

// ---------------------------------------------------------------- language
apply();
const langSel = $("lang");
for (const [code, name] of Object.entries(LANGS)) langSel.add(new Option(name, code, false, code === getLang()));
langSel.addEventListener("change", () => {
  setLang(langSel.value);
  renderFwInfo();
  renderCfgFileInfo();
  checkSettings();
});

// ---------------------------------------------------------------- image
/** Partition table at 0x8000: [{label, type, subtype, offset, size}] */
function partitions(buf, tableOffset = 0x8000) {
  const dataView = new DataView(buf.buffer, buf.byteOffset, buf.byteLength);
  const out = [];
  for (let p = tableOffset; p + 32 <= buf.length && p < tableOffset + 0xc00; p += 32) {
    if (buf[p] !== 0xaa || buf[p + 1] !== 0x50) break; // 0xEBEB = MD5 entry, 0xFF = end
    const label = new TextDecoder().decode(buf.subarray(p + 12, p + 28)).replace(/\0.*$/s, "");
    out.push({ label, type: buf[p + 2], subtype: buf[p + 3], offset: dataView.getUint32(p + 4, true),
               size: dataView.getUint32(p + 8, true) });
  }
  return out;
}

function parseImage(bytes) {
  // application-only image (release -ota.bin / opengr8on_clu_esp32.bin): no partition table, usable for OTA only
  if (bytes[0] === 0xe9 && !partitions(bytes).length && appImageLength(bytes) > 0) {
    const chip = CHIPS[bytes[12] | (bytes[13] << 8)];
    if (!chip) throw new UiError("err_chip_unsupported");
    return { chip, parts: [], appOnly: true };
  }
  const boot = bytes[0] === 0xe9 ? 0 : bytes[0x1000] === 0xe9 ? 0x1000 : -1;
  if (boot < 0) throw new UiError("err_not_full");
  const chip = CHIPS[bytes[boot + 12] | (bytes[boot + 13] << 8)];
  if (!chip) throw new UiError("err_chip_unsupported");
  const parts = partitions(bytes);
  if (!parts.length) throw new UiError("err_no_pt");
  return { chip, parts };
}

/**
 * Regions of the image to write: everything except data partitions other than otadata
 * (nvs = runtime state, phy_init, cfg = settings; storage lies past the image end).
 */
function segments(bytes, parts) {
  const skip = parts.filter((partition) => partition.type === 0x01 && partition.subtype !== 0x00)
    .map((partition) => [partition.offset, partition.offset + partition.size]).sort((left, right) => left[0] - right[0]);
  const out = [];
  let position = 0;
  for (const [start, end] of skip) {
    if (start > position) out.push([position, Math.min(start, bytes.length)]);
    position = Math.max(position, end);
  }
  if (position < bytes.length) out.push([position, bytes.length]);
  return out.filter(([start, end]) => end > start).map(([start, end]) => ({ address: start, data: bytes.slice(start, end) }));
}

function renderFwInfo() {
  const info = $("fw-info");
  info.className = fwInfo ? (fwInfo.ok ? "info ok" : "warn") : "info";
  info.textContent = fwInfo ? fwInfo.render() : "";
}

$("fw").addEventListener("change", async (event) => {
  const file = event.target.files[0];
  image = null;
  fwInfo = null;
  if (file) {
    try {
      const bytes = new Uint8Array(await file.arrayBuffer());
      const { chip, parts, appOnly } = parseImage(bytes);
      const imageName = parseImageName(file.name);
      const cfg = parts.some((partition) => partition.label === "cfg");
      image = { bytes, chip, parts, name: file.name, appOnly: !!appOnly };
      fwInfo = { ok: true, render: () => `${describeImage(imageName)} · ${chip} · ` +
        `${(bytes.length / 1048576).toFixed(2)} MB` +
        (appOnly ? ` · ${t("app_only")}` : cfg ? "" : ` · ${t("fw_no_cfg")}`) };
    } catch (error) {
      fwInfo = { ok: false, render: () => (error.key ? t(error.key, error.vars) : error.message) };
    }
  }
  renderFwInfo();
  syncMode(); // an application-only image allows the network update only
});

// ---------------------------------------------------------------- settings
const form = $("cfg");
function settings() {
  const values = {};
  for (const key of KEYS) values[key] = form.elements[key].value.trim();
  values.wifi_pass = form.elements.wifi_pass.value; // passwords as typed
  values.mqtt_pass = form.elements.mqtt_pass.value;
  values.ota_pass = form.elements.ota_pass.value;
  values.mqtt_off = form.elements.mqtt_off.checked;
  if (values.mqtt_off) values.mqtt_uri = "";
  return values;
}
const hasSettings = (values) => values.mqtt_off || KEYS.some((key) => values[key] !== "");
const writeCfg = () => $("write-cfg").checked;

const otaMode = () => document.querySelector("input[name=mode]:checked")?.value === "ota";

const modeRadio = (modeName) => document.querySelector(`input[name=mode][value=${modeName}]`);

/**
 * Which modes are possible: an application-only image can only go over the network (OTA is the
 * only mode). A mode that becomes impossible is replaced (OTA for an application image, else
 * settings only).
 */
function syncModeAvailability() {
  const appOnly = !!image?.appOnly;
  for (const m of ["install", "update", "settings"]) modeRadio(m).disabled = appOnly;
  const cur = document.querySelector("input[name=mode]:checked");
  if (cur.disabled) modeRadio(appOnly ? "ota" : "settings").checked = true;
}

/**
 * Fields editable only with "Write new settings" checked (download stays available). Over the
 * network, new settings are sent alone (POST /cfg), without a firmware image.
 */
function syncWriteCfg() {
  syncModeAvailability();
  const write = writeCfg();
  for (const fs of form.querySelectorAll(".cfg-fields")) fs.disabled = !write;
  $("cfg-keep-hint").hidden = write;
  $("cfg-ota-hint").hidden = !(write && otaMode());
}
/** Random identity in the firmware's own format (main/clu_state.c): SN 31-bit non-zero, PIN 8 x A-Z0-9. */
function randomSn() {
  const randomWord = new Uint32Array(1);
  do crypto.getRandomValues(randomWord); while ((randomWord[0] & 0x7fffffff) === 0);
  return String(randomWord[0] & 0x7fffffff);
}
function randomPin() {
  const abc = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
  const randomByte = new Uint8Array(1);
  let pin = "";
  while (pin.length < 8) {
    crypto.getRandomValues(randomByte);
    if (randomByte[0] < 252) pin += abc[randomByte[0] % 36]; // 252 = 7 * 36: no modulo bias
  }
  return pin;
}

$("write-cfg").addEventListener("change", () => {
  syncMode();
  if (!writeCfg() || otaMode()) return; // over the network an empty SN / PIN keeps the device's own
  // pre-generate a missing identity so the user sees (and can note) SN and PIN before flashing
  let filled = false;
  if (!form.elements.sn.value) { form.elements.sn.value = randomSn(); filled = true; }
  if (!form.elements.pin.value) { form.elements.pin.value = randomPin(); filled = true; }
  if (filled) form.dispatchEvent(new Event("input")); // validate + remember the SN
});

// a saved settings image (cfg.bin from step 2 or tools/mknvs.py) fills the fields, which stay editable
let cfgFileInfo = null; // {ok, render}, like fwInfo
$("cfg-file").addEventListener("change", async (event) => {
  const file = event.target.files[0];
  cfgFileInfo = null;
  if (file) {
    try {
      const values = parseCfgImage(new Uint8Array(await file.arrayBuffer()));
      for (const key of KEYS) form.elements[key].value = values[key] ?? "";
      form.elements.mqtt_off.checked = !!values.mqtt_off;
      $("write-cfg").checked = true; // no random SN / PIN: the file's values (or none) are kept
      syncMode();
      form.dispatchEvent(new Event("input")); // validate + remember the non-secret fields
      const loadedKeys = KEYS.filter((key) => values[key] !== undefined).join(", ");
      cfgFileInfo = { ok: true, render: () => t("cfg_file_loaded", { name: file.name, keys: loadedKeys || "-" }) };
    } catch {
      cfgFileInfo = { ok: false, render: () => t("err_cfg_file") };
    }
  }
  renderCfgFileInfo();
});

function renderCfgFileInfo() {
  const info = $("cfg-file-info");
  info.className = cfgFileInfo ? (cfgFileInfo.ok ? "info ok" : "warn") : "info";
  info.textContent = cfgFileInfo ? cfgFileInfo.render() : "";
}

// new identity on request (over the network the fields stay empty: the CLU keeps its own)
$("randomize").addEventListener("click", () => {
  form.elements.sn.value = randomSn();
  form.elements.pin.value = randomPin();
  form.dispatchEvent(new Event("input"));
});

function checkSettings() {
  const errors = validate(settings());
  $("cfg-errors").textContent = errors.map((error) => t(error.key, error.vars)).join(" ");
  return errors.length === 0;
}

try { // restore non-secret fields
  const saved = JSON.parse(localStorage.getItem(STORE) || "{}");
  for (const k of ["sn", "wifi_ssid", "mqtt_uri", "mqtt_user"]) if (saved[k]) form.elements[k].value = saved[k];
} catch { /* storage unavailable */ }
syncWriteCfg();
form.addEventListener("input", () => {
  form.elements.mqtt_uri.disabled = form.elements.mqtt_off.checked;
  checkSettings();
  try {
    const values = settings();
    const saved = JSON.parse(localStorage.getItem(STORE) || "{}");
    localStorage.setItem(STORE, JSON.stringify({ ...saved, sn: values.sn, wifi_ssid: values.wifi_ssid, mqtt_uri: values.mqtt_uri,
                                                 mqtt_user: values.mqtt_user }));
  } catch { /* storage unavailable */ }
});

$("download").addEventListener("click", () => {
  if (!checkSettings()) return;
  const values = settings();
  if (!hasSettings(values)) {
    $("cfg-errors").textContent = t("need_setting");
    return;
  }
  const url = URL.createObjectURL(new Blob([buildCfgImage(values)], { type: "application/octet-stream" }));
  const link = Object.assign(document.createElement("a"), { href: url, download: "cfg.bin" });
  link.click();
  setTimeout(() => URL.revokeObjectURL(url), 1000);
});

// ---------------------------------------------------------------- flashing
const logEl = $("log");
const log = (text) => {
  logEl.textContent += text + "\n";
  logEl.scrollTop = logEl.scrollHeight;
};
const terminal = {
  clean() {},
  writeLine: (text) => log(text),
  write: (text) => {
    logEl.textContent += text;
  },
};

/** Flash per the form; resolves to the (closed) port on success, null when cancelled. */
async function flash() {
  const mode = document.querySelector("input[name=mode]:checked").value;
  const values = settings();
  const withCfg = writeCfg(); // else: keep the device's cfg partition
  if (withCfg && !checkSettings()) return null;
  if (mode !== "settings" && !image) throw new UiError("err_select_fw");
  if (mode !== "settings" && image.appOnly) throw new UiError("err_app_only");
  if (mode === "settings" && !withCfg) throw new UiError("err_settings_keep");
  if (mode === "settings" && !hasSettings(values)) throw new UiError("err_fill_setting");
  const fwHasCfg = image && image.parts.some((partition) => partition.label === "cfg" && partition.offset === CFG_OFFSET);
  if (mode !== "settings" && withCfg && !fwHasCfg) throw new UiError("err_fw_no_cfg");
  if (mode === "install" && !confirm(t("confirm_install"))) return null;

  logEl.textContent = "";
  const port = await navigator.serial.requestPort();
  const transport = new Transport(port, true);
  try {
    const loader = new ESPLoader({ transport, baudrate: BAUD, terminal });
    await loader.main();
    const chip = loader.chip.CHIP_NAME;
    if (image && mode !== "settings" && chip !== image.chip)
      throw new UiError("err_wrong_chip", { chip, image: image.chip });
    // settings only: the device must already run firmware with the cfg partition;
    // install keeping the settings: read them before the erase, write them back after
    let kept = null;
    if (mode === "settings" || (mode === "install" && !withCfg)) {
      const partitionTable = partitions(await loader.readFlash(0x8000, 0xc00), 0);
      const devCfg = partitionTable.some((partition) => partition.label === "cfg" && partition.offset === CFG_OFFSET && partition.size >= CFG_SIZE);
      if (mode === "settings" && !devCfg) throw new UiError("err_device_no_cfg");
      if (mode === "install") {
        const cur = devCfg && fwHasCfg ? await loader.readFlash(CFG_OFFSET, CFG_SIZE) : null;
        kept = cur && cur.some((byte) => byte !== 0xff) ? cur : null;
        log(t(kept ? "log_cfg_kept" : "log_cfg_none"));
      }
    } else if (mode === "update" && !withCfg) {
      log(t("log_cfg_kept"));
    }

    const files = mode === "settings" ? [] : segments(image.bytes, image.parts);
    if (withCfg) files.push({ address: CFG_OFFSET, data: buildCfgImage(values) });
    else if (kept) files.push({ address: CFG_OFFSET, data: kept });
    const total = files.reduce((sum, file) => sum + file.data.length, 0);
    const done = new Array(files.length).fill(0);
    progress.hidden = false;
    progress.value = 0;
    for (const file of files) log(`0x${file.address.toString(16).padStart(5, "0")}  ${file.data.length} bytes`);
    await loader.writeFlash({
      fileArray: files,
      flashMode: "keep",
      flashFreq: "keep",
      flashSize: "keep",
      eraseAll: mode === "install",
      compress: true,
      reportProgress: (fileIndex, written) => {
        done[fileIndex] = written;
        progress.value = done.reduce((sum, fileWritten) => sum + fileWritten, 0) / total;
      },
    });
    progress.value = 1;
    log(`\n${t("done", { mode: t(`mode_${mode}`) })}`);
    return port; // the monitor resets the chip into the firmware
  } finally {
    await transport.disconnect().catch(() => {});
  }
}

// ---------------------------------------------------------------- network update (OTA)
const otaHost = $("ota-host");
const progress = $("progress");
let otaBlob = null; // object URL of the application image offered by the fallback

/**
 * Board and variant of a firmware file, from its name (web/image_name.js).
 * @param {ReturnType<typeof parseImageName>} imageName parsed file name, null if not in the format
 * @returns {string} e.g. "KinCony F8 · CLU MySensors · N16R8"
 */
function describeImage(imageName) {
  if (!imageName) return t("unknown_board");
  const variant = imageName.type === "gate" ? (imageName.variant === "alarm" ? "GATE ALARM" : "GATE HTTP")
    : `CLU ${imageName.variant === "mysensors" ? "MySensors" : "TF-Bus"}`;
  return `${DEVICES[imageName.device] || imageName.device} · ${variant} · ${imageName.memory}`;
}

function otaFallback(base, app) {
  if (otaBlob) URL.revokeObjectURL(otaBlob);
  otaBlob = URL.createObjectURL(new Blob([app], { type: "application/octet-stream" }));
  $("ota-open").href = `${base}/`;
  $("ota-save").href = otaBlob;
  $("ota-save").download = image.appOnly ? image.name : otaImageName(image.name);
  $("ota-fallback").hidden = false;
}

/**
 * Send to a running CLU: the application image (POST /ota), or with "Write new settings" the
 * settings image alone (POST /cfg). The page is HTTPS and the CLU plain HTTP on the LAN: only
 * browsers with local network access (Chrome, after the user allows it) let the request through;
 * otherwise the CLU's own upload page is offered (firmware only).
 */
async function otaFlash() {
  const withCfg = writeCfg();
  if (!withCfg && !image) throw new UiError("err_select_fw");
  const { base, password } = otaTarget();
  let body, path, passwordOkStatus; // the empty probe request: its status when the password is right
  if (withCfg) {
    if (!checkSettings()) return;
    // the CLU needs an OTA password in the new settings: keep the current one unless a new one is typed
    const values = settings();
    body = buildCfgImage({ ...values, ota_pass: values.ota_pass || password });
    path = "/cfg";
    passwordOkStatus = 400; // size check comes after the password check
  } else {
    try {
      body = appImage(image.bytes, image.parts);
    } catch (error) {
      throw new UiError(error.message);
    }
    path = "/ota";
    passwordOkStatus = 411;
  }

  logEl.textContent = "";
  $("ota-fallback").hidden = true;
  const auth = basicAuth(password);
  const post = (requestBody) => fetch(`${base}${path}`, {
    method: "POST",
    headers: { Authorization: auth, "Content-Type": "application/octet-stream" },
    body: requestBody,
    cache: "no-store",
    targetAddressSpace: "local", // Chrome local network access; ignored elsewhere
  });
  progress.hidden = false;
  progress.removeAttribute("value"); // fetch has no upload progress: indeterminate
  try {
    log(t("log_ota_check", { base }));
    let response;
    try {
      response = await post(new Uint8Array(0)); // password check
    } catch {
      log(t("log_ota_blocked"));
      if (withCfg) throw new UiError("err_cfg_blocked");
      otaFallback(base, body);
      return;
    }
    if (response.status === 401) throw new UiError("err_ota_auth");
    if (response.status !== passwordOkStatus) throw new UiError("err_ota_unexpected", { status: response.status });
    log(t(withCfg ? "log_cfg_upload" : "log_ota_upload", { size: (body.length / 1048576).toFixed(2) }));
    try {
      response = await post(body);
    } catch {
      throw new UiError("err_ota_lost");
    }
    const text = (await response.text().catch(() => "")).trim();
    if (!response.ok) throw new UiError("err_ota_status", { status: response.status, text });
    log(`\n${t(withCfg ? "done_cfg_net" : "done_ota", { base })}`);
  } finally {
    progress.hidden = true;
    progress.value = 0;
  }
}

/** CLU address and OTA password from the form (network update and network log). */
function otaTarget() {
  const base = cluBase(otaHost.value);
  if (!base) throw new UiError("err_clu_addr");
  const password = $("ota-pw").value;
  const passwordLength = new TextEncoder().encode(password).length;
  if (passwordLength < 8 || passwordLength > 64) throw new UiError("err_ota_pass");
  return { base, password };
}

// ---------------------------------------------------------------- log: UART (USB) or the CLU's GET /log (network)
const monEl = $("mon-log");
const logView = new LogView(monEl);
const note = (key) => `--- ${t(`mon_${key}`)} ---`;
let netBase = ""; // CLU the network log is connected to
const uartMonitor = new Monitor(logView, {
  note,
  onState: (on) => showMonitor(uartMonitor, on, t(on ? "mon_on" : "mon_off", { baud: CONSOLE_BAUD })),
});
const netMonitor = new NetMonitor(logView, {
  note,
  onState: (on) => showMonitor(netMonitor, on, t(on ? "mon_on_net" : "mon_off", { base: netBase })),
});
let monitor = uartMonitor; // the source the log panel shows

/** Show the log panel for @p source (started / stopped). */
function showMonitor(source, on, stateText) {
  monitor = source;
  const net = source === netMonitor;
  $("mon").hidden = false;
  $("mon-title").dataset.i18n = net ? "mon_title_net" : "mon_title";
  $("mon-title").textContent = t($("mon-title").dataset.i18n);
  $("mon-reset").hidden = net; // no reset line over the network
  $("mon-stop").disabled = !on;
  $("mon-reset").disabled = !on;
  $("mon-state").textContent = stateText;
}

async function startUartMonitor(port, reset) {
  try {
    await uartMonitor.start(port, { reset });
    monEl.scrollIntoView({ behavior: "smooth", block: "nearest" });
  } catch (error) {
    log(`\n${t("error")}: ${t("mon_fail")} (${error?.message || error})`);
  }
}

/** Open the log of the CLU at the OTA address (GET /log, OTA password): history first, then live. */
async function startNetMonitor() {
  const { base, password } = otaTarget();
  await uartMonitor.stop();
  netBase = base;
  logView.clear(); // the CLU sends its buffered history again
  try {
    await netMonitor.start(`${base}/log`, basicAuth(password));
  } catch (error) {
    if (!(error instanceof HttpError)) throw new UiError("err_log_blocked");
    if (error.status === 401) throw new UiError("err_ota_auth");
    if (error.status === 404) throw new UiError("err_log_off");
    throw new UiError("err_ota_unexpected", { status: error.status });
  }
  monEl.scrollIntoView({ behavior: "smooth", block: "nearest" });
}

$("mon-open").addEventListener("click", async () => {
  if (otaMode()) {
    try {
      await startNetMonitor();
    } catch (error) {
      log(`\n${t("error")}: ${error?.message || error}`);
    }
    return;
  }
  await uartMonitor.stop();
  try {
    await startUartMonitor(await navigator.serial.requestPort(), false);
  } catch { /* port chooser closed */ }
});
$("mon-reset").addEventListener("click", () => uartMonitor.reset().catch(() => {}));
$("mon-stop").addEventListener("click", () => monitor.stop());
$("mon-clear").addEventListener("click", () => logView.clear());
$("mon-save").addEventListener("click", () => {
  const url = URL.createObjectURL(new Blob([logView.text()], { type: "text/plain" }));
  const stamp = new Date().toISOString().slice(0, 19).replace(/[:T]/g, "-");
  const source = monitor === netMonitor ? "net" : "uart";
  Object.assign(document.createElement("a"), { href: url, download: `clu-${source}-${stamp}.log` }).click();
  setTimeout(() => URL.revokeObjectURL(url), 1000);
});

const btn = $("flash");
const hasSerial = "serial" in navigator;
const mode = () => document.querySelector("input[name=mode]:checked").value;
/** Serial modes need Web Serial; the network update does not. */
function syncMode() {
  syncWriteCfg();
  const ota = mode() === "ota";
  $("ota-net").hidden = !ota;
  $("boot-hint").hidden = ota;
  $("ota-fallback").hidden ||= !ota;
  btn.dataset.i18n = ota ? (writeCfg() ? "ota_cfg_btn" : "ota_btn") : "flash_btn";
  btn.textContent = t(btn.dataset.i18n);
  btn.disabled = !ota && !hasSerial;
  // the log button opens the UART log (board on USB) or, for the network update, the CLU's log over
  // the network; the panel of the other one is closed
  $("mon-open").disabled = !ota && !hasSerial;
  $("mon-open").dataset.i18n = ota ? "mon_open_net" : "mon_open";
  $("mon-open").textContent = t($("mon-open").dataset.i18n);
  const otherSource = ota ? uartMonitor : netMonitor;
  if (monitor === otherSource && !$("mon").hidden) {
    otherSource.stop().finally(() => {
      if (monitor === otherSource && otaMode() === ota) $("mon").hidden = true;
    });
  }
}
for (const r of document.querySelectorAll("input[name=mode]")) r.addEventListener("change", syncMode);
if (!hasSerial) $("no-serial").hidden = false;
try {
  otaHost.value = JSON.parse(localStorage.getItem(STORE) || "{}").ota_host || "";
} catch { /* storage unavailable */ }
otaHost.addEventListener("change", () => {
  try {
    const saved = JSON.parse(localStorage.getItem(STORE) || "{}");
    localStorage.setItem(STORE, JSON.stringify({ ...saved, ota_host: otaHost.value.trim() }));
  } catch { /* storage unavailable */ }
});
syncMode();

btn.addEventListener("click", async () => {
  btn.disabled = true;
  try {
    if (mode() === "ota") {
      await otaFlash();
      return;
    }
    await uartMonitor.stop(); // frees the port for the flasher
    const port = await flash();
    if (port) {
      logView.clear();
      await startUartMonitor(port, true);
    }
  } catch (error) {
    if (error?.name !== "NotFoundError") log(`\n${t("error")}: ${error?.message || error}`); // NotFoundError = port chooser closed
  } finally {
    syncMode();
  }
});
