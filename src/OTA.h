#pragma once
// ═══════════════════════════════════════════════════════════════════════════════
//  Web-based OTA update over a self-hosted WiFi Access Point
//  ──────────────────────────────────────────────────────────────────────────────
//  When activated the ESP32 creates its own open WiFi network (no password).
//  A captive portal and mDNS hostname open the update page automatically on
//  most phones and laptops — no manual URL entry needed.
//
//    1. Connect to WiFi  →  "XIAO-OTA-Update"  (no password)
//       → Most devices will automatically show/open the firmware upload page.
//       → If not, navigate to: http://esp32ota.local  or  http://192.168.4.1
//    2. Select the firmware file:  .pio/build/<env>/firmware.bin
//    3. Press "Upload Firmware". The LED strip fills cyan as the upload progresses.
//    4. LEDs flash green on success (or red on failure) before the device reboots.
//
//  Public API
//  ──────────────────────────────────────────────────────────────────────────────
//    startOTAMode()              – start AP, captive portal DNS, mDNS, web server
//    handleOTALoop()             – call every loop(); returns false when done/timed out
//    isOTAActive()               – returns true while the server is running
//    getOTAProgress()            – upload progress 0–100 (0 = idle/waiting for upload)
//    setOTACallbacks(ok, fail)   – register callbacks invoked before reboot/cleanup
//
//  Legacy compatibility wrappers (used by existing main.cpp code):
//    setupOTA()                  – no-op (nothing to pre-initialize)
//    handleOTA()                 – calls handleOTALoop()
//    startDirectOTA()            – calls startOTAMode()
//    isNetworkServiceActive()    – calls isOTAActive()
//    isOTARunning()              – calls isOTAActive()
//    disableWiFi()               – stops OTA server and turns off WiFi
// ═══════════════════════════════════════════════════════════════════════════════

#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <ESPmDNS.h>
#include <Update.h>
#include <stdlib.h>

// ── Configuration ─────────────────────────────────────────────────────────────
#define OTA_AP_SSID      "ESP32-Sandbox-OTA"       // WiFi SSID users will see
#define OTA_AP_PASSWORD  ""                     // Empty = open network (no password)
#define OTA_MDNS_NAME    "esp32sandbox"   // Reachable at http://esp32sandbox.local
#define OTA_TIMEOUT_MS   300000UL               // Auto-exit after 5 minutes
// Device identifier embedded in the binary and checked by the upload page before
// sending. Must be unique per product. Must not contain ' \ or newline.
#define OTA_DEVICE_ID    "ESP32Sandbox"
// ─────────────────────────────────────────────────────────────────────────────

// Embed the device ID as a searchable marker in the firmware binary.
// Define this in your main .cpp:
//   volatile const char OTA_DEVICE_MARKER[] = "OTAID:" OTA_DEVICE_ID;
// The extern declaration below references it from startOTAMode(), which
// prevents any linker/LTO pass from discarding the symbol.
extern volatile const char OTA_DEVICE_MARKER[];

static WebServer     _otaServer(80);
static DNSServer     _otaDns;
static bool          _otaActive    = false;
static bool          _otaSuccess   = false;
static bool          _otaFailed    = false;
static unsigned long _otaStartTime = 0;
static uint8_t       _otaProgress  = 0;   // 0–100, updated during upload

// Optional callbacks invoked just before reboot (success) or cleanup (failure).
static void (*_otaOnSuccess)() = nullptr;
static void (*_otaOnFailure)() = nullptr;

// Optional LED config hooks provided by main firmware.
typedef uint16_t (*OTAGetLedCountCb)();
typedef bool (*OTASetLedCountCb)(uint16_t);
static OTAGetLedCountCb _otaGetLedCount = nullptr;
static OTASetLedCountCb _otaSetLedCount = nullptr;
static uint16_t _otaMaxLedCount = 300;
static bool _otaConfigRebootPending = false;

// ── Upload page (dark-themed, two sections: software update + image update) ──
static const char OTA_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="en">
<head>
  <meta charset="UTF-8">
  <meta name="viewport" content="width=device-width, initial-scale=1">
  <title>ESP32 Sandbox - Update Portal</title>
  <style>
    * { box-sizing: border-box; }
    body { font-family: Arial, sans-serif; max-width: 520px; margin: 40px auto;
           padding: 0 20px; background: #1a1a2e; color: #ccc; }
    h1   { color: #4fc3f7; font-size: 1.4rem; margin-bottom: 4px; }
    h2   { color: #888; font-size: 0.95rem; font-weight: normal; margin-top: 0; margin-bottom: 20px; }
    h3   { color: #4fc3f7; font-size: 1rem; margin: 0 0 8px; }
    .card { background: #16213e; border: 1px solid #2a2a5a; border-radius: 8px;
            padding: 16px 20px; margin-bottom: 24px; }
    p    { font-size: 0.85rem; color: #999; line-height: 1.5; margin: 0 0 8px; }
    code { background: #333; padding: 2px 5px; border-radius: 3px; font-size: 0.82rem; }
    label { display: block; margin: 12px 0 6px; font-size: 0.9rem; color: #aaa; }
    input[type=file] { display: block; width: 100%; padding: 8px; background: #0f3460;
                       border: 1px solid #444; border-radius: 4px; color: #ccc; font-size: 0.9rem; }
    button { margin-top: 12px; width: 100%; padding: 12px; background: #4fc3f7;
             color: #111; border: none; border-radius: 4px; font-size: 1rem;
             font-weight: bold; cursor: pointer; }
    button:hover  { background: #81d4fa; }
    button:active { background: #0288d1; }
    .bar-wrap { display: none; margin-top: 12px; background: #333;
                border-radius: 4px; height: 22px; overflow: hidden; }
    .bar { height: 100%; width: 0%; background: #4fc3f7; transition: width 0.25s ease;
           text-align: center; line-height: 22px; font-size: 0.8rem;
           color: #111; font-weight: bold; }
    .status { margin-top: 8px; font-size: 0.9rem; min-height: 1.2em; }
    .success { color: #69f0ae; }
    .error   { color: #ef5350; }
  </style>
</head>
<body>
  <h1>ESP32 Sandbox - Update Portal</h1>

  <div class="card">
    <h3>Software Update</h3>
    <p>Installs new device software. The device will reboot automatically after a successful update.</p>
    <p>Update file: <code>firmware.bin</code></p>
    <form id="fw-form">
      <label for="fw-file">Select update file (.bin)</label>
      <input type="file" id="fw-file" accept=".bin" required>
      <button type="submit">Install Software Update</button>
    </form>
    <div class="bar-wrap" id="fw-bar-wrap"><div class="bar" id="fw-bar">0%</div></div>
    <div class="status" id="fw-status"></div>
  </div>

  <div class="card">
    <h3>Image Update</h3>
    <p>Uploads new images to the device. The device will reboot automatically after a successful upload.</p>
    <p>Image file: <code>littlefs.bin</code></p>
    <form id="fs-form">
      <label for="fs-file">Select image file (.bin)</label>
      <input type="file" id="fs-file" accept=".bin" required>
      <button type="submit">Upload Images</button>
    </form>
    <div class="bar-wrap" id="fs-bar-wrap"><div class="bar" id="fs-bar">0%</div></div>
    <div class="status" id="fs-status"></div>
  </div>

  <div class="card">
    <h3>LED Configuration</h3>
    <p>Set the active strip length for animations. Device will reboot to apply.</p>
    <label for="led-count">Number of LEDs</label>
    <input type="number" id="led-count" min="1" max="300" step="1" required>
    <button type="button" id="led-save">Save LED Count</button>
    <div class="status" id="cfg-status"></div>
  </div>

  <script>
    var DEVICE_ID = ')rawliteral" OTA_DEVICE_ID R"rawliteral(';
    var ESP32_MAGIC = [0x32, 0x54, 0xCD, 0xAB];

    // Scan a DataView for a byte sequence; returns the index or -1.
    function findBytes(view, pattern, searchLimit) {
      var limit = Math.min(view.byteLength - pattern.length, searchLimit !== undefined ? searchLimit : view.byteLength);
      outer: for (var i = 0; i <= limit; i++) {
        for (var j = 0; j < pattern.length; j++) {
          if (view.getUint8(i + j) !== pattern[j]) continue outer;
        }
        return i;
      }
      return -1;
    }

    function strToBytes(s) {
      var b = []; for (var i = 0; i < s.length; i++) b.push(s.charCodeAt(i)); return b;
    }

    // Validate that `file` is a firmware.bin intended for this device.
    // Returns a Promise that resolves on success or rejects with an error message.
    function validateFirmwareBin(file) {
      return new Promise(function(resolve, reject) {
        var reader = new FileReader();
        reader.onload = function(e) {
          var view = new DataView(e.target.result);
          if (findBytes(view, ESP32_MAGIC, 65536) === -1) {
            reject('This does not appear to be a valid ESP32 firmware file.'); return;
          }
          if (findBytes(view, strToBytes('OTAID:' + DEVICE_ID)) === -1) {
            reject('This software update is not intended for this device.'); return;
          }
          resolve();
        };
        reader.onerror = function() { reject('Could not read the selected file.'); };
        reader.readAsArrayBuffer(file);
      });
    }

    function doUpload(formId, fileId, barWrapId, barId, statusId, endpoint, requiredFilename, validator) {
      document.getElementById(formId).addEventListener('submit', function(e) {
        e.preventDefault();
        var file = document.getElementById(fileId).files[0];
        if (!file) { setStatus(statusId, 'Please select a .bin file first.', false); return; }
        if (file.name !== requiredFilename) {
          setStatus(statusId, 'Wrong file \u2014 please select \u201c' + requiredFilename + '\u201d.', false); return;
        }
        var check = validator ? validator(file) : Promise.resolve();
        check.then(function() { sendFile(file, barWrapId, barId, statusId, endpoint); })
             .catch(function(msg) { setStatus(statusId, msg, false); });
      });
    }

    function sendFile(file, barWrapId, barId, statusId, endpoint) {
      setStatus(statusId, 'Uploading\u2026', null);
      document.getElementById(barWrapId).style.display = 'block';
      var bar = document.getElementById(barId);
      bar.style.width = '0%'; bar.textContent = '0%';
      var xhr = new XMLHttpRequest();
      xhr.open('POST', endpoint);
      xhr.upload.onprogress = function(ev) {
        if (ev.lengthComputable) {
          var pct = Math.round(ev.loaded / ev.total * 100);
          bar.style.width = pct + '%'; bar.textContent = pct + '%';
          setStatus(statusId, 'Uploading\u2026 ' + pct + '%', null);
        }
      };
      xhr.onload  = function() {
        var ok = xhr.status === 200 && xhr.responseText.indexOf('success') !== -1;
        setStatus(statusId, xhr.responseText, ok);
      };
      xhr.onerror = function() { setStatus(statusId, 'Network error \u2014 upload failed.', false); };
      var data = new FormData(); data.append('file', file); xhr.send(data);
    }

    function setStatus(id, msg, ok) {
      var el = document.getElementById(id);
      el.textContent = msg;
      el.className = 'status ' + (ok === true ? 'success' : ok === false ? 'error' : '');
    }

    function loadLedConfig() {
      fetch('/api/config')
        .then(function(r) { return r.json(); })
        .then(function(cfg) {
          var input = document.getElementById('led-count');
          if (typeof cfg.max === 'number') input.max = String(cfg.max);
          input.value = String(cfg.current || 1);
        })
        .catch(function() {
          setStatus('cfg-status', 'Could not load LED config.', false);
        });
    }

    function saveLedConfig() {
      var input = document.getElementById('led-count');
      var value = parseInt(input.value, 10);
      if (!Number.isFinite(value)) {
        setStatus('cfg-status', 'Enter a valid LED count.', false);
        return;
      }

      setStatus('cfg-status', 'Saving...', null);
      fetch('/api/config', {
        method: 'POST',
        headers: { 'Content-Type': 'application/x-www-form-urlencoded' },
        body: 'led_count=' + encodeURIComponent(String(value))
      })
        .then(function(r) { return r.json(); })
        .then(function(resp) {
          if (resp.ok) {
            setStatus('cfg-status', 'Saved. Rebooting to apply...', true);
          } else {
            setStatus('cfg-status', resp.error || 'Failed to save LED config.', false);
          }
        })
        .catch(function() {
          setStatus('cfg-status', 'Network error while saving.', false);
        });
    }

    document.getElementById('led-save').addEventListener('click', saveLedConfig);
    doUpload('fw-form', 'fw-file', 'fw-bar-wrap', 'fw-bar', 'fw-status', '/update',    'firmware.bin', validateFirmwareBin);
    doUpload('fs-form', 'fs-file', 'fs-bar-wrap', 'fs-bar', 'fs-status', '/update-fs', 'littlefs.bin', null);
    loadLedConfig();
  </script>
</body>
</html>
)rawliteral";

// ── Request handlers ──────────────────────────────────────────────────────────

static void _otaHandleRoot() {
  _otaServer.send_P(200, "text/html", OTA_HTML);
}

// Sent after the upload stream ends — gives the browser a final status message.
static void _otaHandleUpdateDone() {
  bool ok = !Update.hasError();
  _otaServer.send(200, "text/plain",
    ok ? "Update success! Device is rebooting\xe2\x80\xa6"
       : "Update FAILED \xe2\x80\x94 check Serial monitor for details.");
  if (ok) _otaSuccess = true;
  else    _otaFailed  = true;
}

// Called repeatedly as the browser streams the file bytes.
static void _otaHandleUpload() {
  HTTPUpload& upload = _otaServer.upload();
  if (upload.status == UPLOAD_FILE_START) {
    _otaProgress = 0;
    Serial.printf("[OTA] Receiving: %s\n", upload.filename.c_str());
    if (!Update.begin(UPDATE_SIZE_UNKNOWN)) Update.printError(Serial);
  } else if (upload.status == UPLOAD_FILE_WRITE) {
    if (Update.write(upload.buf, upload.currentSize) != upload.currentSize) {
      Update.printError(Serial);
    } else {
      if (upload.totalSize > 0)
        _otaProgress = (uint8_t)((Update.progress() * 100UL) / upload.totalSize);
      Serial.printf("[OTA] %u%%\r", _otaProgress);
    }
  } else if (upload.status == UPLOAD_FILE_END) {
    _otaProgress = 100;
    if (Update.end(true))
      Serial.printf("\n[OTA] Upload complete \xe2\x80\x94 %u bytes.\n", upload.totalSize);
    else
      Update.printError(Serial);
  }
}

// Captive portal redirect — catches all unrecognised paths.
static void _otaHandleNotFound() {
  _otaServer.sendHeader("Location", "/");
  _otaServer.send(302, "text/plain", "");
}

// Android captive portal probe — expects 204 or a redirect.
static void _otaHandleGenerate204() {
  _otaServer.sendHeader("Location", "/");
  _otaServer.send(302, "text/plain", "");
}

static bool _otaParseLedCountArg(uint16_t& outCount) {
  if (!_otaServer.hasArg("led_count")) {
    return false;
  }

  String raw = _otaServer.arg("led_count");
  char* endPtr = nullptr;
  long parsed = strtol(raw.c_str(), &endPtr, 10);
  if (endPtr == raw.c_str() || *endPtr != '\0') {
    return false;
  }
  if (parsed < 1 || parsed > _otaMaxLedCount) {
    return false;
  }

  outCount = (uint16_t)parsed;
  return true;
}

static void _otaHandleConfigGet() {
  if (_otaGetLedCount == nullptr) {
    _otaServer.send(503, "application/json", "{\"ok\":false,\"error\":\"LED config is not available\"}");
    return;
  }

  String body = "{\"ok\":true,\"current\":";
  body += String(_otaGetLedCount());
  body += ",\"max\":";
  body += String(_otaMaxLedCount);
  body += "}";
  _otaServer.send(200, "application/json", body);
}

static void _otaHandleConfigPost() {
  if (_otaSetLedCount == nullptr || _otaGetLedCount == nullptr) {
    _otaServer.send(503, "application/json", "{\"ok\":false,\"error\":\"LED config is not available\"}");
    return;
  }

  uint16_t requested = 0;
  if (!_otaParseLedCountArg(requested)) {
    String body = "{\"ok\":false,\"error\":\"Invalid led_count. Use 1..";
    body += String(_otaMaxLedCount);
    body += "\"}";
    _otaServer.send(400, "application/json", body);
    return;
  }

  if (!_otaSetLedCount(requested)) {
    _otaServer.send(500, "application/json", "{\"ok\":false,\"error\":\"Failed to persist LED count\"}");
    return;
  }

  _otaConfigRebootPending = true;
  _otaServer.send(200, "application/json", "{\"ok\":true,\"rebooting\":true}");
}

// ── LittleFS (filesystem / image) upload handlers ────────────────────────────

static void _otaHandleFsDone() {
  bool ok = !Update.hasError();
  _otaServer.send(200, "text/plain",
    ok ? "Image upload success! Device is rebooting\xe2\x80\xa6"
       : "Image upload FAILED \xe2\x80\x94 check Serial monitor for details.");
  if (ok) _otaSuccess = true;
  else    _otaFailed  = true;
}

static void _otaHandleFsUpload() {
  HTTPUpload& upload = _otaServer.upload();
  if (upload.status == UPLOAD_FILE_START) {
    _otaProgress = 0;
    Serial.printf("[OTA-FS] Receiving: %s\n", upload.filename.c_str());
    // U_SPIFFS targets the LittleFS/SPIFFS partition instead of the app partition.
    if (!Update.begin(UPDATE_SIZE_UNKNOWN, U_SPIFFS)) Update.printError(Serial);
  } else if (upload.status == UPLOAD_FILE_WRITE) {
    if (Update.write(upload.buf, upload.currentSize) != upload.currentSize) {
      Update.printError(Serial);
    } else {
      if (upload.totalSize > 0)
        _otaProgress = (uint8_t)((Update.progress() * 100UL) / upload.totalSize);
      Serial.printf("[OTA-FS] %u%%\r", _otaProgress);
    }
  } else if (upload.status == UPLOAD_FILE_END) {
    _otaProgress = 100;
    if (Update.end(true))
      Serial.printf("\n[OTA-FS] Upload complete \xe2\x80\x94 %u bytes.\n", upload.totalSize);
    else
      Update.printError(Serial);
  }
}

// ── Public API ────────────────────────────────────────────────────────────────

/**
 * Register optional callbacks that fire just before the device reboots (success)
 * or returns to normal mode (failure / timeout). Use these to drive LEDs etc.
 */
void setOTACallbacks(void (*onSuccess)(), void (*onFailure)()) {
  _otaOnSuccess = onSuccess;
  _otaOnFailure = onFailure;
}

void setOTAConfigCallbacks(OTAGetLedCountCb getLedCountCb, OTASetLedCountCb setLedCountCb, uint16_t maxLedCount) {
  _otaGetLedCount = getLedCountCb;
  _otaSetLedCount = setLedCountCb;
  _otaMaxLedCount = maxLedCount > 0 ? maxLedCount : 300;
}

/** Returns the current upload progress as a percentage (0 = idle, 1–100 = uploading). */
uint8_t getOTAProgress() { return _otaProgress; }

/**
 * Start the OTA AP, captive-portal DNS server, mDNS hostname, and web server.
 * Call once when the user activates OTA mode (long press on Button 3).
 */
void startOTAMode() {
  if (_otaActive) return;

  Serial.println(F("[OTA] Starting WiFi Access Point..."));
  WiFi.mode(WIFI_AP);

  bool apStarted = (strlen(OTA_AP_PASSWORD) >= 8)
                     ? WiFi.softAP(OTA_AP_SSID, OTA_AP_PASSWORD)
                     : WiFi.softAP(OTA_AP_SSID);

  if (!apStarted) {
    Serial.println(F("[OTA] ERROR: Failed to start Access Point!"));
    return;
  }

  // Captive-portal DNS: respond to every hostname with the AP's IP so the OS
  // automatically pops up the "Sign in to network" prompt.
  _otaDns.start(53, "*", WiFi.softAPIP());

  // mDNS: lets users type http://esp32ota.local if the captive portal is dismissed.
  if (MDNS.begin(OTA_MDNS_NAME))
    MDNS.addService("http", "tcp", 80);

  Serial.println(F("[OTA] +=================================+"));
  Serial.println(F("[OTA] |     OTA UPDATE MODE ACTIVE      |"));
  Serial.println(F("[OTA] +=================================+"));
  Serial.print  (F("[OTA] | WiFi network : ")); Serial.println(F(OTA_AP_SSID));
  Serial.print  (F("[OTA] | Device ID    : ")); Serial.println((const char*)OTA_DEVICE_MARKER + 6); // skip OTAID: prefix
  Serial.println(F("[OTA] | mDNS URL     : http://" OTA_MDNS_NAME ".local"));
  Serial.println(F("[OTA] | Direct URL   : http://192.168.4.1"));
  Serial.println(F("[OTA] | Software     : firmware.bin"));
  Serial.println(F("[OTA] | Images       : littlefs.bin"));
  Serial.println(F("[OTA] +=================================+"));

  // Captive portal detection endpoints (iOS, Android, Windows).
  _otaServer.on("/hotspot-detect.html",       HTTP_GET, _otaHandleRoot);
  _otaServer.on("/library/test/success.html", HTTP_GET, _otaHandleRoot);
  _otaServer.on("/generate_204",              HTTP_GET, _otaHandleGenerate204);
  _otaServer.on("/gen_204",                   HTTP_GET, _otaHandleGenerate204);
  _otaServer.on("/ncsi.txt",                  HTTP_GET, _otaHandleRoot);
  _otaServer.on("/connecttest.txt",           HTTP_GET, _otaHandleRoot);
  _otaServer.on("/canonical.html",            HTTP_GET, _otaHandleRoot);

  _otaServer.on("/",          HTTP_GET,  _otaHandleRoot);
  _otaServer.on("/api/config", HTTP_GET,  _otaHandleConfigGet);
  _otaServer.on("/api/config", HTTP_POST, _otaHandleConfigPost);
  _otaServer.on("/update",    HTTP_POST, _otaHandleUpdateDone, _otaHandleUpload);
  _otaServer.on("/update-fs", HTTP_POST, _otaHandleFsDone,     _otaHandleFsUpload);
  _otaServer.onNotFound(_otaHandleNotFound);
  _otaServer.begin();

  _otaActive    = true;
  _otaSuccess   = false;
  _otaFailed    = false;
  _otaConfigRebootPending = false;
  _otaProgress  = 0;
  _otaStartTime = millis();
}

/**
 * Call this every loop() iteration while OTA is active.
 * Returns true while the server is running,
 * returns false once finished (success or timeout).
 */
bool handleOTALoop() {
  if (!_otaActive) return false;

  _otaDns.processNextRequest();
  _otaServer.handleClient();

  // Reboot after a short delay so the HTTP response reaches the browser.
  if (_otaSuccess) {
    Serial.println(F("[OTA] Rebooting..."));
    delay(1500); // Let the HTTP response reach the browser.
    if (_otaOnSuccess) _otaOnSuccess();
    ESP.restart();
  }

  if (_otaConfigRebootPending) {
    Serial.println(F("[OTA] LED config updated. Rebooting..."));
    delay(1500); // Let the HTTP response reach the browser.
    ESP.restart();
  }

  // Upload failed — run callback then return to normal mode.
  if (_otaFailed) {
    Serial.println(F("[OTA] Upload failed — returning to normal mode."));
    if (_otaOnFailure) _otaOnFailure();
    _otaServer.stop();
    _otaDns.stop();
    MDNS.end();
    WiFi.softAPdisconnect(true);
    WiFi.mode(WIFI_OFF);
    _otaActive   = false;
    _otaFailed   = false;
    _otaProgress = 0;
    return false;
  }

  // Auto-exit after timeout so the device doesn't stay in AP mode forever.
  if ((millis() - _otaStartTime) >= OTA_TIMEOUT_MS) {
    Serial.println(F("[OTA] Timeout -- returning to normal mode."));
    if (_otaOnFailure) _otaOnFailure();
    _otaServer.stop();
    _otaDns.stop();
    MDNS.end();
    WiFi.softAPdisconnect(true);
    WiFi.mode(WIFI_OFF);
    _otaActive   = false;
    _otaProgress = 0;
    return false;
  }

  return true;
}

/** Returns true while the OTA web server is running. */
bool isOTAActive() { return _otaActive; }

// ── Legacy compatibility wrappers ─────────────────────────────────────────────
// These maintain backward compatibility with existing main.cpp call sites.

/** No-op — the new OTA system needs no pre-initialization. */
void setupOTA() {
  Serial.println(F("[OTA] OTA system ready — call startDirectOTA() or startOTAMode() to begin."));
}

/** Services the OTA web server if active (called from loop()). */
void handleOTA() { handleOTALoop(); }

/** Starts the OTA access point and web server. */
void startDirectOTA() { startOTAMode(); }

/** Returns true while the OTA server is running. */
bool isNetworkServiceActive() { return _otaActive; }

/** Returns true while the OTA server is running. */
bool isOTARunning() { return _otaActive; }

/**
 * Disable WiFi and stop OTA server.
 * Shuts down the AP, DNS, mDNS, and web server, then powers off WiFi.
 */
void disableWiFi() {
  if (_otaActive) {
    _otaServer.stop();
    _otaDns.stop();
    MDNS.end();
    WiFi.softAPdisconnect(true);
    _otaActive   = false;
    _otaProgress = 0;
  }
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  Serial.println(F("[OTA] WiFi disabled."));
}
