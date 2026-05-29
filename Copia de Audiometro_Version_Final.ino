/*
 ╔══════════════════════════════════════════════════════════════════╗
 ║        AudioScope Pro v3 — ESP32 Audiometry System              ║
 ║        OPTIMIZADO para ESP32 4MB — HTML en PROGMEM chunks       ║
 ║        + Backup automático en microSD                           ║
 ║                                                                  ║
 ║  LIBRERÍAS:                                                      ║
 ║  ─ ESPAsyncWebServer by lacamera                                ║
 ║  ─ AsyncTCP by dvarrel                                          ║
 ║  ─ ArduinoJson by bblanchon (v6)                               ║
 ║  ─ LittleFS (incluida en ESP32 Arduino Core)                   ║
 ║  ─ SD (incluida en ESP32 Arduino Core)                         ║
 ║                                                                  ║
 ║  HARDWARE:                                                       ║
 ║  ─ Botón OD  → GPIO 13 → GND                                   ║
 ║  ─ Botón OI  → GPIO 15 → GND                                   ║
 ║  ─ LED OD    → GPIO 25 → resistencia → GND                     ║
 ║  ─ LED OI    → GPIO 26 → resistencia → GND                     ║
 ║  ─ SD VCC    → 3.3V                                            ║
 ║  ─ SD GND    → GND                                             ║
 ║  ─ SD MOSI   → GPIO 23                                         ║
 ║  ─ SD MISO   → GPIO 19                                         ║
 ║  ─ SD SCK    → GPIO 18                                         ║
 ║  ─ SD CS     → GPIO 5                                          ║
 ║                                                                  ║
 ║  ALIMENTACIÓN:                                                   ║
 ║  ─ Batería LiPo → TP4056 (BAT+/BAT-)                          ║
 ║  ─ TP4056 OUT+  → ESP32 VIN                                    ║
 ║  ─ TP4056 OUT-  → ESP32 GND                                    ║
 ╚══════════════════════════════════════════════════════════════════╝
*/

#include <WiFi.h>
#include <ESPAsyncWebServer.h>
#include <AsyncTCP.h>
#include <LittleFS.h>
#include <ArduinoJson.h>
#include <SD.h>
#include <SPI.h>

// ── Pines módulo MicroSD ──
#define SD_CS   5   // Chip Select

// ── Estado de la SD ──
bool sdDisponible = false;

// ── Inicializar SD ──
void initSD(){
  if(SD.begin(SD_CS)){
    sdDisponible = true;
    Serial.println("[SD] Tarjeta lista ✓");
    // Crear archivo si no existe
    if(!SD.exists("/audiometria_db.json")){
      File f = SD.open("/audiometria_db.json", FILE_WRITE);
      if(f){ f.print("{\"patients\":[],\"sessions\":[]}"); f.close(); }
    }
  } else {
    sdDisponible = false;
    Serial.println("[SD] Sin tarjeta — solo LittleFS");
  }
}

// ── Backup en SD ──
void backupSD(const String& json){
  if(!sdDisponible) return;
  File f = SD.open("/audiometria_db.json", FILE_WRITE);
  if(f){
    f.print(json);
    f.close();
    Serial.println("[SD] Backup guardado ✓");
  } else {
    Serial.println("[SD] Error al escribir backup");
  }
}

// ── Base de datos en LittleFS ──
#define DB_FILE "/db.json"
SemaphoreHandle_t dbMutex = NULL;

String readDB(){
  if(!LittleFS.exists(DB_FILE)) return "{\"patients\":[],\"sessions\":[]}";
  File f = LittleFS.open(DB_FILE, "r");
  if(!f) return "{\"patients\":[],\"sessions\":[]}";
  String s = f.readString(); f.close();
  return s;
}

bool writeDB(const String& json){
  if(xSemaphoreTake(dbMutex, pdMS_TO_TICKS(3000)) != pdTRUE) return false;
  File f = LittleFS.open(DB_FILE, "w");
  if(!f){ xSemaphoreGive(dbMutex); return false; }
  f.print(json); f.close();
  xSemaphoreGive(dbMutex);

  // ── Backup automático en SD ──
  backupSD(json);

  return true;
}

// ── Modo Access Point — red propia del ESP32 ──
const char* AP_SSID = "AudioScope";
const char* AP_PASS = "12345678";          // mínimo 8 caracteres (WPA2)
const IPAddress AP_IP(192, 168, 4, 1);
const IPAddress AP_GATEWAY(192, 168, 4, 1);
const IPAddress AP_SUBNET(255, 255, 255, 0);

#define BTN_OD    13
#define BTN_OI    15
#define TOUCH_THRESHOLD 40  // Ajusta este valor según sensibilidad deseada
#define LED_OD    25
#define LED_OI    26
#define LED_WIFI   2

AsyncWebServer server(80);
AsyncWebSocket ws("/ws");

bool lastRawOD = false, lastRawOI = false;
bool stableOD  = false, stableOI  = false;
unsigned long lastDebounceOD = 0, lastDebounceOI = 0;
const unsigned long DEBOUNCE_MS = 50;

// ─────────────────────────────────────────────────
// HTML dividido en partes para no agotar la RAM
// ─────────────────────────────────────────────────

const char HTML_1[] PROGMEM = R"rawliteral(<!DOCTYPE html>
<html lang="es">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width,initial-scale=1.15,minimum-scale=1,maximum-scale=3">
<title>AudioScope Pro v3</title>
<style>
@import url('https://fonts.googleapis.com/css2?family=JetBrains+Mono:wght@300;400;500;700&family=DM+Sans:ital,wght@0,300;0,400;0,500;0,600;0,700;0,900;1,400&display=swap');
:root{
  /* ── Paleta Universidad Militar Nueva Granada ── */
  --bg:#f4f6f2;
  --surface:#ffffff;
  --surface2:#f7f9f5;
  --surface3:#eef1eb;
  --border:#cdd6c4;
  --border2:#b8c8ae;
  --right:#8b1a1a;        /* rojo UMNG */
  --right-dim:rgba(139,26,26,.10);
  --right-glow:rgba(139,26,26,.22);
  --left:#1a3a6b;         /* azul marino UMNG */
  --left-dim:rgba(26,58,107,.10);
  --left-glow:rgba(26,58,107,.22);
  --text:#1e2d1a;
  --text2:#2d4a28;
  --dim:#4a6340;
  --dim2:#6a8a60;
  --green:#2d5a27;        /* verde militar UMNG */
  --green-dim:rgba(45,90,39,.12);
  --orange:#c8a84b;       /* dorado UMNG */
  --yellow:#a88830;
  --purple:#8b1a1a;
  --mono:'JetBrains Mono',monospace;
  --sans:'DM Sans',sans-serif;
  --r:10px;
  --rl:14px;
  --sh:0 2px 12px rgba(0,0,0,.08);
  --sh2:0 4px 24px rgba(0,0,0,.12);
}
*{margin:0;padding:0;box-sizing:border-box;}
body{background:var(--bg);color:var(--text);font-family:var(--sans);min-height:100vh;font-size:15px;background-image:url("data:image/svg+xml,%3Csvg width='60' height='60' viewBox='0 0 60 60' xmlns='http://www.w3.org/2000/svg'%3E%3Cg fill='none' fill-rule='evenodd'%3E%3Cg fill='%232d5a27' fill-opacity='0.03'%3E%3Cpath d='M36 34v-4h-2v4h-4v2h4v4h2v-4h4v-2h-4zm0-30V0h-2v4h-4v2h4v4h2V6h4V4h-4zM6 34v-4H4v4H0v2h4v4h2v-4h4v-2H6zM6 4V0H4v4H0v2h4v4h2V6h4V4H6z'/%3E%3C/g%3E%3C/g%3E%3C/svg%3E");}
header{display:flex;align-items:center;justify-content:space-between;padding:12px 26px;
  border-bottom:3px solid #c8a84b;
  background:linear-gradient(135deg,#8b1a1a 0%,#b02222 100%);
  position:sticky;top:0;z-index:200;
  box-shadow:0 2px 12px rgba(139,26,26,.3);
}
.logo{font-family:var(--mono);font-size:18px;color:var(--right);letter-spacing:2px;display:flex;align-items:center;gap:8px;}
.logo span{color:var(--dim);}
.logo-badge{font-size:9px;background:rgba(200,168,75,.2);color:#c8a84b;border:1px solid rgba(200,168,75,.4);padding:2px 7px;border-radius:20px;letter-spacing:2px;font-weight:500;}
.hbar{display:flex;gap:12px;align-items:center;font-family:var(--mono);font-size:11px;color:rgba(255,255,255,.7);}
.ws-dot{width:7px;height:7px;border-radius:50%;background:var(--orange);transition:background .3s;}
.ws-dot.ok{background:var(--green);box-shadow:0 0 8px var(--green);}
.dot-g{width:6px;height:6px;border-radius:50%;background:var(--green);box-shadow:0 0 10px var(--green);animation:blink 2.5s infinite;}
@keyframes blink{0%,100%{opacity:1}50%{opacity:.25}}
.tabs{display:flex;border-bottom:2px solid #b8c8ae;background:#f7f9f5;
  position:sticky;top:53px;z-index:190;overflow-x:auto;
  box-shadow:0 2px 6px rgba(45,90,39,.08);
}
.tab{padding:12px 22px;font-family:var(--mono);font-size:11px;letter-spacing:1.5px;color:#4a6340;
  cursor:pointer;border-bottom:3px solid transparent;transition:all .2s;text-transform:uppercase;white-space:nowrap;}
.tab:hover{color:#8b1a1a;background:rgba(139,26,26,.05);}
.tab.active{color:#8b1a1a;border-bottom-color:#c8a84b;background:rgba(139,26,26,.06);font-weight:700;}
.tab-panel{display:none;padding:22px 26px;max-width:1400px;margin:0 auto;}
.tab-panel.active{display:block;}

/* ── CARDS ── */
.card{background:var(--surface);border:1px solid #cdd6c4;border-left:3px solid #c8a84b;border-radius:var(--rl);padding:22px;margin-bottom:20px;box-shadow:0 2px 10px rgba(45,90,39,.07);}
.stitle{font-family:var(--mono);font-size:10px;letter-spacing:2.5px;color:#2d5a27;text-transform:uppercase;margin-bottom:14px;display:flex;align-items:center;gap:8px;font-weight:700;}
.stitle::before{content:'';display:inline-block;width:3px;height:12px;background:#c8a84b;border-radius:2px;opacity:.9;}
.fg{display:flex;flex-direction:column;gap:6px;}
.fl{font-family:var(--mono);font-size:10px;color:var(--dim);letter-spacing:1.5px;text-transform:uppercase;}
input[type=text],input[type=number],input[type=date],select,textarea{
  background:var(--surface2);border:1px solid var(--border2);border-radius:8px;
  color:var(--text);font-family:var(--mono);font-size:13px;padding:10px 13px;
  outline:none;transition:border-color .2s,box-shadow .2s;width:100%;
}
input:focus,select:focus,textarea:focus{border-color:var(--right);box-shadow:0 0 0 3px rgba(251,113,133,.1);}
textarea{resize:vertical;min-height:65px;}

/* ── BUTTONS ── */
.btn{padding:9px 18px;border-radius:8px;border:1px solid;font-family:var(--mono);font-size:11px;
  cursor:pointer;letter-spacing:1px;transition:all .2s;background:transparent;text-transform:uppercase;}
.btn-r{border-color:rgba(251,113,133,.35);color:var(--right);}
.btn-r:hover{background:rgba(251,113,133,.12);border-color:var(--right);box-shadow:0 0 16px rgba(251,113,133,.15);}
.btn-l{border-color:rgba(56,189,248,.35);color:var(--left);}
.btn-l:hover{background:rgba(56,189,248,.12);}
.btn-g{border-color:rgba(52,211,153,.35);color:var(--green);}
.btn-g:hover{background:rgba(52,211,153,.1);}
.btn-y{border-color:rgba(251,191,36,.35);color:var(--yellow);}
.btn-y:hover{background:rgba(251,191,36,.1);}
.btn-p{border-color:rgba(167,139,250,.35);color:var(--purple);}
.btn-p:hover{background:rgba(167,139,250,.1);}
.btn-x{border-color:rgba(56,189,248,.35);color:var(--left);}
.btn-x:hover{background:rgba(56,189,248,.1);}
.btn-sg{background:linear-gradient(135deg,#2d5a27,#3a7a32);color:#ffffff;border-color:#2d5a27;font-weight:700;}
.btn-sg:hover{box-shadow:0 0 20px rgba(45,90,39,.35);transform:translateY(-1px);}

/* ── GRIDS ── */
.g2{display:grid;grid-template-columns:1fr 1fr;gap:16px;}
.g3{display:grid;grid-template-columns:1fr 1fr 1fr;gap:16px;}
.g4{display:grid;grid-template-columns:1fr 1fr 1fr 2fr;gap:13px;}
.ga{display:grid;grid-template-columns:repeat(auto-fill,minmax(260px,1fr));gap:14px;}

/* ── ESP BAR ── */
.espbar{display:flex;align-items:center;gap:11px;flex-wrap:wrap;margin-bottom:20px;
  background:var(--surface);border:1px solid var(--border2);border-radius:var(--r);
  padding:12px 18px;box-shadow:var(--sh);}
.phys-dot{width:9px;height:9px;border-radius:50%;background:var(--border);
  transition:all .15s;display:inline-block;margin-right:4px;}
.phys-dot.ar{background:var(--right);box-shadow:0 0 10px var(--right);}
.phys-dot.al{background:var(--left);box-shadow:0 0 10px var(--left);}

/* ── EAR PANELS ── */
.ears{display:grid;grid-template-columns:1fr 1fr;gap:20px;margin-bottom:20px;}
.epanel{background:var(--surface);border:1px solid var(--border2);border-radius:var(--rl);padding:22px;position:relative;overflow:hidden;transition:box-shadow .3s;}
.epanel::before{content:'';position:absolute;top:0;left:0;right:0;height:3px;border-radius:var(--rl) var(--rl) 0 0;}
.epanel.er::before{background:linear-gradient(90deg,#8b1a1a,rgba(139,26,26,.3));}
.epanel.el::before{background:linear-gradient(90deg,#1a3a6b,rgba(26,58,107,.3));}
.epanel.glow-r{box-shadow:0 0 24px rgba(139,26,26,.2),var(--sh);}
.epanel.glow-l{box-shadow:0 0 24px rgba(26,58,107,.2),var(--sh);}
.etitle{font-size:15px;font-weight:700;margin-bottom:18px;display:flex;align-items:center;gap:10px;color:var(--text);}
.badge{font-family:var(--mono);font-size:10px;padding:3px 9px;border-radius:20px;letter-spacing:1.5px;font-weight:500;}
.er .badge{background:rgba(251,113,133,.12);color:var(--right);border:1px solid rgba(251,113,133,.25);}
.el .badge{background:rgba(56,189,248,.12);color:var(--left);border:1px solid rgba(56,189,248,.25);}
.sgroup{margin-bottom:18px;}
.shead{display:flex;justify-content:space-between;align-items:center;margin-bottom:9px;}
.sname{font-family:var(--mono);font-size:10px;color:var(--dim);letter-spacing:1.5px;text-transform:uppercase;}
.sval{font-family:var(--mono);font-size:15px;font-weight:700;}
.er .sval{color:var(--right);}.el .sval{color:var(--left);}
input[type=range]{-webkit-appearance:none;width:100%;height:5px;border-radius:3px;background:var(--surface3);outline:none;cursor:pointer;border:none;box-shadow:none;padding:0;}
.er input[type=range]::-webkit-slider-thumb{-webkit-appearance:none;width:18px;height:18px;border-radius:50%;background:var(--right);box-shadow:0 0 12px var(--right-glow);cursor:pointer;transition:transform .15s;}
.er input[type=range]::-webkit-slider-thumb:hover{transform:scale(1.15);}
.el input[type=range]::-webkit-slider-thumb{-webkit-appearance:none;width:18px;height:18px;border-radius:50%;background:var(--left);box-shadow:0 0 12px var(--left-glow);cursor:pointer;transition:transform .15s;}
.el input[type=range]::-webkit-slider-thumb:hover{transform:scale(1.15);}

/* ── FREQ BUTTONS ── */
.fgrid{display:grid;grid-template-columns:repeat(8,1fr);gap:5px;margin-bottom:18px;}
.fbtn{background:var(--surface2);border:1px solid var(--border2);color:var(--dim);
  font-family:var(--mono);font-size:10px;padding:8px 3px;border-radius:6px;
  cursor:pointer;text-align:center;transition:all .2s;font-weight:500;}
.fbtn:hover{border-color:var(--dim2);color:var(--text2);}
.er .fbtn.sel{border-color:var(--right);color:var(--right);background:rgba(251,113,133,.1);box-shadow:inset 0 0 8px rgba(251,113,133,.08);}
.el .fbtn.sel{border-color:var(--left);color:var(--left);background:rgba(56,189,248,.1);}

/* ── ACTION BUTTONS ── */
.arow{display:grid;grid-template-columns:1fr 1fr;gap:9px;margin-bottom:12px;}
.abtn{padding:13px;border-radius:9px;border:1.5px solid;font-family:var(--sans);font-size:13px;
  font-weight:600;letter-spacing:.5px;cursor:pointer;transition:all .2s;text-transform:uppercase;
  text-align:center;user-select:none;background:transparent;}
.abtn-pr{border-color:rgba(251,113,133,.4);color:var(--right);}
.abtn-pr:hover,.abtn-pr.on{background:var(--right);color:#0a1a28;box-shadow:0 0 22px rgba(251,113,133,.4);}
.abtn-pl{border-color:rgba(56,189,248,.4);color:var(--left);}
.abtn-pl:hover,.abtn-pl.on{background:var(--left);color:#1a0810;box-shadow:0 0 22px rgba(56,189,248,.4);}
.abtn-cancel{border-color:rgba(90,133,168,.3);color:var(--dim);font-size:11px;}
.abtn-cancel:hover{border-color:var(--left);color:var(--left);}
.respbtn{width:100%;padding:16px;border-radius:10px;border:2px solid;font-family:var(--sans);
  font-size:14px;font-weight:700;letter-spacing:1.5px;cursor:pointer;text-transform:uppercase;
  transition:all .2s;text-align:center;background:transparent;}
.respbtn-r{border-color:rgba(251,113,133,.35);color:var(--right);}
.respbtn-l{border-color:rgba(56,189,248,.35);color:var(--left);}
.respbtn.pulse-r{animation:pr 1.1s infinite;}
.respbtn.pulse-l{animation:pl 1.1s infinite;}
@keyframes pr{0%,100%{box-shadow:0 0 0 0 rgba(251,113,133,.4)}50%{box-shadow:0 0 0 14px rgba(251,113,133,0)}}
@keyframes pl{0%,100%{box-shadow:0 0 0 0 rgba(56,189,248,.4)}50%{box-shadow:0 0 0 14px rgba(56,189,248,0)}}

/* ── COUNTDOWN ── */
.cdwrap{display:none;position:absolute;top:14px;right:14px;align-items:center;gap:6px;z-index:5;}
.cdwrap.show{display:flex;}
.cdring{position:relative;width:42px;height:42px;}
.cdring svg{transform:rotate(-90deg);}
.cdring circle{fill:none;stroke-width:3.5;}
.ringbg{stroke:var(--border);}
.ringR{stroke:var(--right);stroke-dasharray:100;stroke-dashoffset:0;transition:stroke-dashoffset .08s linear;}
.ringL{stroke:var(--left);stroke-dasharray:100;stroke-dashoffset:0;transition:stroke-dashoffset .08s linear;}
.cdnum{position:absolute;top:50%;left:50%;transform:translate(-50%,-50%);font-family:var(--mono);font-size:14px;font-weight:700;}
.cdnum.cr{color:var(--right);}.cdnum.cl{color:var(--left);}

/* ── WAVE PANELS ── */
.waves{display:grid;grid-template-columns:1fr 1fr;gap:20px;margin-bottom:20px;}
.wpanel{background:var(--surface);border:1px solid var(--border2);border-radius:var(--rl);padding:18px;box-shadow:var(--sh);}
canvas.ag{border:1.5px solid var(--border2);border-radius:8px;background:#ffffff;display:block;width:100%;max-width:100%;height:auto;cursor:crosshair;}

/* ── TABLE ── */
.dtbl{width:100%;border-collapse:collapse;font-family:var(--mono);font-size:11px;margin-top:14px;}
.dtbl th{background:var(--surface3);color:var(--dim);font-size:10px;letter-spacing:2px;text-transform:uppercase;
  padding:9px 10px;text-align:center;border-bottom:1px solid var(--border);}
.dtbl td{padding:8px 10px;text-align:center;border-bottom:1px solid rgba(42,74,106,.3);}
.dtbl tr:hover td{background:rgba(251,113,133,.04);}
.vr{color:var(--right);font-weight:600;}.vl{color:var(--left);font-weight:600;}.ve{color:var(--dim2);}

/* ── CALIBRATION ── */
.cal-grid{display:grid;grid-template-columns:repeat(8,1fr);gap:8px;margin:14px 0;}
.cal-cell{background:var(--surface2);border:1px solid var(--border2);border-radius:9px;padding:10px 6px;text-align:center;}
.cal-freq{font-family:var(--mono);font-size:10px;color:var(--dim);margin-bottom:6px;letter-spacing:1px;}
.cal-inp{width:100%;background:transparent;border:none;border-bottom:1px solid var(--border);
  color:var(--yellow);font-family:var(--mono);font-size:13px;text-align:center;outline:none;padding:4px;}
.cal-inp:focus{border-bottom-color:var(--yellow);}
.cal-bar{height:4px;border-radius:2px;background:var(--border2);margin-top:7px;overflow:hidden;}
.cal-fill{height:100%;background:var(--yellow);transition:width .3s;border-radius:2px;}
.cal-st{display:flex;align-items:center;gap:8px;font-family:var(--mono);font-size:11px;padding:10px 14px;border-radius:8px;margin-bottom:14px;}
.cal-st.play{background:rgba(251,191,36,.08);border:1px solid rgba(251,191,36,.25);color:var(--yellow);}
.cal-st.idle{background:var(--surface2);border:1px solid var(--border2);color:var(--dim);}

/* ── PATIENT CARDS ── */
.pc{background:var(--surface);border:1px solid var(--border2);border-radius:var(--r);padding:16px;
  cursor:pointer;transition:all .25s;position:relative;overflow:hidden;}
.pc::before{content:'';position:absolute;left:0;top:0;bottom:0;width:3px;background:var(--dim2);border-radius:2px 0 0 2px;transition:background .2s;}
.pc:hover{border-color:rgba(251,113,133,.3);transform:translateY(-2px);box-shadow:var(--sh);}
.pc:hover::before,.pc.sel::before{background:var(--right);}
.pc.sel{border-color:rgba(251,113,133,.3);background:rgba(251,113,133,.04);}
.pc-name{font-size:14px;font-weight:700;margin-bottom:4px;color:var(--text);}
.pc-meta{font-family:var(--mono);font-size:10px;color:var(--dim);margin-bottom:9px;letter-spacing:.5px;}
.pc-diag{font-family:var(--mono);font-size:10px;padding:3px 9px;border-radius:20px;display:inline-block;font-weight:500;}
.dn{background:rgba(52,211,153,.1);color:var(--green);border:1px solid rgba(52,211,153,.25);}
.dl{background:rgba(251,191,36,.1);color:var(--yellow);border:1px solid rgba(251,191,36,.25);}
.dm{background:rgba(251,146,60,.1);color:var(--orange);border:1px solid rgba(251,146,60,.25);}
.ds{background:rgba(56,189,248,.1);color:var(--left);border:1px solid rgba(56,189,248,.25);}
.dp{background:rgba(90,133,168,.1);color:var(--dim);border:1px solid rgba(90,133,168,.25);}

/* ── SESSION ITEMS ── */
.si{background:var(--surface2);border:1px solid var(--border2);border-radius:9px;padding:14px;margin-bottom:9px;cursor:pointer;transition:all .2s;}
.si:hover{border-color:rgba(90,133,168,.5);background:var(--surface3);}
.si-d{font-family:var(--mono);font-size:11px;color:var(--purple);}
.si-g{font-size:13px;font-weight:600;margin:4px 0;color:var(--text);}
.si-p{font-family:var(--mono);font-size:10px;color:var(--dim);}

/* ── SEARCH BAR ── */
.sb{position:relative;margin-bottom:14px;}
.sb input{padding-left:36px;}
.sb-ic{position:absolute;left:12px;top:50%;transform:translateY(-50%);color:var(--dim);font-size:14px;pointer-events:none;}

/* ── STATS ── */
.stat{background:var(--surface);border:1px solid var(--border2);border-radius:var(--r);padding:16px;text-align:center;box-shadow:var(--sh);}
.sv{font-family:var(--mono);font-size:28px;font-weight:700;color:var(--right);}
.sl{font-family:var(--mono);font-size:10px;color:var(--dim);margin-top:5px;letter-spacing:1.5px;}

/* ── MODAL ── */
.modal-bg{display:none;position:fixed;inset:0;background:rgba(30,40,60,.55);z-index:500;
  align-items:center;justify-content:center;backdrop-filter:blur(4px);}
.modal-bg.show{display:flex;}
.modal{background:#ffffff;border:1.5px solid var(--border2);border-radius:var(--rl);
  padding:28px;max-width:480px;width:90%;max-height:90vh;overflow-y:auto;box-shadow:0 8px 40px rgba(0,0,0,.14);}
.modal h3{font-size:18px;margin-bottom:20px;color:var(--right);font-weight:700;}
.mr{margin-bottom:14px;}
.mb{display:flex;gap:9px;margin-top:20px;justify-content:flex-end;}

/* ── REPORT BOX ── */
.rbox{background:var(--surface);border:1px solid var(--border2);border-radius:var(--rl);padding:22px;min-height:120px;display:none;margin-top:18px;box-shadow:var(--sh2);}
.rbox.show{display:block;}

/* ── MISC ── */
.sep{height:1px;background:var(--border2);margin:16px 0;}
.empty{text-align:center;padding:48px 18px;color:var(--dim);}
.empty .ic{font-size:46px;margin-bottom:13px;opacity:.7;}

/* ── FLASH MESSAGE ── */
.fm{position:fixed;bottom:24px;right:24px;background:#ffffff;border:1.5px solid rgba(10,144,96,.5);
  color:#0a9060;font-family:var(--mono);font-size:12px;padding:10px 18px;border-radius:9px;
  z-index:999;animation:si2 .3s ease;pointer-events:none;box-shadow:0 4px 16px rgba(0,0,0,.12);}
.fm.err{border-color:rgba(56,189,248,.4);color:var(--left);}
@keyframes si2{from{transform:translateY(18px);opacity:0}to{transform:translateY(0);opacity:1}}
@keyframes fo{0%,70%{opacity:1}100%{opacity:0}}

/* ═══ RESPONSIVE TABLETS Y MÓVIL ═══ */
@media(max-width:1024px){
  .g4{grid-template-columns:1fr 1fr;}
  .tab{padding:10px 14px;font-size:10px;}
}
@media(max-width:860px){
  .ears,.waves,.g2,.g3,.g4{grid-template-columns:1fr;}
  .fgrid{grid-template-columns:repeat(4,1fr);}
  .cal-grid{grid-template-columns:repeat(4,1fr);}
  .tab-panel{padding:14px 12px;}
  header{padding:10px 14px;}
  .logo{font-size:15px;}
  .card{padding:16px;}
  .epanel{padding:16px;}
  canvas.ag{height:auto;}
}
@media(max-width:600px){
  .fgrid{grid-template-columns:repeat(4,1fr);gap:3px;}
  .fbtn{font-size:9px;padding:6px 2px;}
  .arow{grid-template-columns:1fr;}
  .g3{grid-template-columns:1fr;}
  .ears{gap:12px;}
  .etitle{font-size:13px;}
  .sval{font-size:13px;}
  .abtn{padding:11px;font-size:12px;}
  .respbtn{padding:13px;font-size:13px;}
  header{flex-wrap:wrap;gap:8px;}
  .hbar{flex-wrap:wrap;gap:8px;}
  .tabs{top:0;position:relative;}
  .tab{padding:9px 11px;font-size:9px;letter-spacing:.8px;}
  .espbar{padding:8px 10px;gap:7px;}
  .espbar input[type=number]{width:44px;}
  canvas.ag{width:100%!important;}
  .dtbl{font-size:10px;}
  .dtbl th,.dtbl td{padding:6px 5px;}
  .modal{padding:20px 16px;}
  .login-box{padding:28px 18px 24px;}
  .login-roles{grid-template-columns:1fr 1fr 1fr;gap:7px;}
  .role-btn{padding:14px 6px 10px;}
  .role-icon{font-size:24px;}
  .role-name{font-size:8px;}
  .stat{padding:12px 8px;}
  .sv{font-size:22px;}
}
@media(max-width:400px){
  .login-roles{grid-template-columns:1fr;gap:8px;}
  .fgrid{grid-template-columns:repeat(4,1fr);}
}

/* ════════════════════════════════════════════════
   LOGIN — Navy warm redesign
   ════════════════════════════════════════════════ */
#login-screen{
  position:fixed;inset:0;z-index:9999;
  display:flex;align-items:center;justify-content:center;
  background:linear-gradient(135deg,#eef2eb 0%,#f7f9f5 50%,#e8eee4 100%);
  overflow:hidden;
}
#login-canvas{position:absolute;inset:0;width:100%;height:100%;pointer-events:none;z-index:0;}
.login-scene{position:absolute;inset:0;overflow:hidden;pointer-events:none;}
.login-scene::before{display:none;}
.login-grid-lines{display:none;}
.login-box{
  position:relative;
  background:#ffffff;
  border:1.5px solid #b8c8ae;
  border-top:4px solid #c8a84b;
  border-radius:20px;
  padding:44px 42px 38px;
  width:100%;max-width:440px;
  box-shadow:0 8px 40px rgba(45,90,39,.15);
}
.login-box::before{
  content:'';position:absolute;top:0;left:50%;transform:translateX(-50%);
  width:50%;height:1px;
  background:linear-gradient(90deg,transparent,rgba(251,113,133,.5),transparent);
}
.login-header{text-align:center;margin-bottom:36px;}
.login-logo{font-family:var(--mono);font-size:26px;letter-spacing:4px;margin-bottom:8px;display:inline-flex;align-items:center;gap:0;}
.login-logo .ll{color:#8b1a1a;font-weight:700;}
.login-logo .ls{color:#2d5a27;font-weight:400;}
.login-logo .lv{font-size:10px;color:var(--purple);vertical-align:super;letter-spacing:2px;margin-left:4px;font-weight:400;}
.login-subtitle{font-family:var(--mono);font-size:10px;color:var(--dim);letter-spacing:3px;margin-top:4px;}
.login-step{font-family:var(--mono);font-size:9px;color:var(--dim);letter-spacing:2.5px;text-transform:uppercase;
  margin-bottom:14px;display:flex;align-items:center;gap:10px;}
.login-step::after{content:'';flex:1;height:1px;background:var(--border2);}
.step-num{width:20px;height:20px;border-radius:50%;border:1px solid var(--dim2);
  display:flex;align-items:center;justify-content:center;font-size:9px;color:var(--dim);flex-shrink:0;transition:all .3s;}
.step-num.done{border-color:var(--green);color:var(--green);background:rgba(52,211,153,.1);}
.login-roles{display:grid;grid-template-columns:1fr 1fr 1fr;gap:11px;margin-bottom:28px;}
.role-btn{
  background:linear-gradient(145deg,#ffffff,#f0f6ff);
  border:1.5px solid #d1dbe8;
  border-radius:16px;padding:22px 8px 16px;
  cursor:pointer;transition:all .3s cubic-bezier(.17,.67,.35,1.2);
  text-align:center;position:relative;overflow:hidden;
  box-shadow:0 4px 14px rgba(0,80,160,.07);
  transform-style:preserve-3d;
}
.role-btn::after{
  content:'';position:absolute;inset:0;border-radius:16px;
  background:linear-gradient(135deg,rgba(255,255,255,.8),rgba(200,225,255,.2));
  opacity:0;transition:opacity .3s;
}
.role-btn:hover{
  transform:translateY(-8px) scale(1.04) rotateX(6deg);
  box-shadow:0 16px 36px rgba(0,100,200,.16);
  border-color:rgba(0,119,204,.4);
}
.role-btn:hover::after{opacity:1;}
.role-btn:active{transform:translateY(-2px) scale(.98);}
.role-btn::after{content:'';position:absolute;inset:0;opacity:0;transition:opacity .25s;}
.role-btn:hover{transform:translateY(-3px);border-color:rgba(251,113,133,.3);box-shadow:0 8px 24px rgba(0,0,0,.3);}
.role-btn.sel-audio{border-color:rgba(139,26,26,.5);background:rgba(139,26,26,.07);
  box-shadow:0 0 24px rgba(139,26,26,.15),inset 0 1px 0 rgba(139,26,26,.15);}
.role-btn.sel-recep{border-color:rgba(45,90,39,.5);background:rgba(45,90,39,.07);
  box-shadow:0 0 24px rgba(45,90,39,.15),inset 0 1px 0 rgba(45,90,39,.15);}
.role-btn.sel-tec{border-color:rgba(26,58,107,.5);background:rgba(26,58,107,.07);
  box-shadow:0 0 24px rgba(26,58,107,.15),inset 0 1px 0 rgba(26,58,107,.15);}
.role-icon{font-size:32px;margin-bottom:11px;display:block;transition:transform .35s cubic-bezier(.17,.67,.35,1.4);filter:drop-shadow(0 2px 6px rgba(0,80,200,.15));}
.role-btn:hover .role-icon{transform:scale(1.22) translateY(-3px) rotate(-4deg);}
.role-name{font-family:var(--mono);font-size:9px;letter-spacing:1.5px;color:var(--dim2);text-transform:uppercase;transition:color .2s;font-weight:500;}
.role-btn.sel-audio .role-name{color:#8b1a1a;}
.role-btn.sel-recep .role-name{color:#2d5a27;}
.role-btn.sel-tec .role-name{color:#1a3a6b;}
.role-access{font-family:var(--mono);font-size:8px;color:var(--dim2);margin-top:5px;line-height:1.7;transition:color .2s;}
.role-btn.sel-audio .role-access{color:rgba(251,113,133,.6);}
.role-btn.sel-recep .role-access{color:rgba(167,139,250,.6);}
.role-btn.sel-tec .role-access{color:rgba(251,146,60,.6);}
/* ── PASSWORD FIELD — interactive ── */
.login-pw-section{overflow:hidden;max-height:0;opacity:0;transform:translateY(-8px);
  transition:max-height .45s cubic-bezier(.16,1,.3,1),opacity .35s ease,transform .35s ease;margin-bottom:0;}
.login-pw-section.show{max-height:160px;opacity:1;transform:translateY(0);margin-bottom:18px;}
.pw-field-wrap{position:relative;border-radius:12px;padding:2px;background:var(--pw-grad,rgba(251,113,133,.15));
  transition:background .3s;}
.pw-field-wrap::before{content:'';position:absolute;inset:0;border-radius:12px;
  background:var(--pw-grad,rgba(251,113,133,.15));filter:blur(8px);opacity:0;
  transition:opacity .3s;z-index:0;}
.pw-field-wrap.focused::before{opacity:1;}
.pw-inner{position:relative;background:#f8fafc;border-radius:10px;
  display:flex;align-items:center;border:1.5px solid var(--pw-color,rgba(251,113,133,.3));
  transition:border-color .25s,box-shadow .25s;overflow:hidden;z-index:1;}
.pw-field-wrap.focused .pw-inner{
  border-color:var(--pw-color,rgba(251,113,133,.7));
  box-shadow:0 0 0 3px var(--pw-glow,rgba(251,113,133,.12)),0 4px 20px rgba(0,0,0,.3);}
.pw-icon{padding:0 14px;font-size:17px;opacity:.7;transition:opacity .2s;flex-shrink:0;}
.pw-field-wrap.focused .pw-icon{opacity:1;}
#pw-input{flex:1;background:transparent;border:none;outline:none;
  color:#1a2535;font-family:var(--mono);font-size:15px;letter-spacing:3px;
  padding:14px 0;caret-color:var(--pw-color,#0077cc);}
#pw-input::placeholder{letter-spacing:1px;font-size:13px;color:var(--dim2);}
.pw-eye{background:none;border:none;color:var(--dim);cursor:pointer;font-size:16px;
  padding:0 14px;transition:all .2s;flex-shrink:0;line-height:1;}
.pw-eye:hover{color:var(--text);transform:scale(1.1);}
/* dots progress bar */
.pw-dots{display:flex;gap:5px;padding:8px 14px 10px;justify-content:center;}
.pw-dot{width:7px;height:7px;border-radius:50%;background:var(--border);
  transition:background .2s,transform .15s,box-shadow .2s;flex-shrink:0;}
.pw-dot.fill{background:var(--pw-color,#fb7185);transform:scale(1.2);
  box-shadow:0 0 6px var(--pw-glow,rgba(251,113,133,.6));}
/* error message */
.login-err{font-family:var(--mono);font-size:11px;color:var(--left);min-height:18px;margin-bottom:13px;
  text-align:center;display:flex;align-items:center;justify-content:center;gap:6px;}
.login-err:not(:empty){animation:errIn .25s ease;}
@keyframes errIn{from{opacity:0;transform:translateY(-4px)}to{opacity:1;transform:translateY(0)}}
.login-enter{width:100%;padding:15px;border-radius:11px;border:none;font-family:var(--mono);
  font-size:12px;font-weight:700;letter-spacing:3px;cursor:pointer;transition:all .25s;position:relative;overflow:hidden;}
.login-enter.btn-audio{background:linear-gradient(135deg,#8b1a1a,#8b1a1a);color:#ffffff;}
.login-enter.btn-recep{background:linear-gradient(135deg,#2d5a27,#3a7a32);color:#ffffff;}
.login-enter.btn-tec{background:linear-gradient(135deg,#1a3a6b,#2a5090);color:#ffffff;}
.login-enter.btn-default{background:var(--surface2);color:var(--dim2);cursor:not-allowed;}
.login-enter:not(.btn-default):hover{transform:translateY(-2px);box-shadow:0 10px 28px rgba(0,0,0,.35);}
@keyframes shake{0%,100%{transform:translateX(0)}15%{transform:translateX(-8px)}30%{transform:translateX(8px)}45%{transform:translateX(-6px)}60%{transform:translateX(6px)}75%{transform:translateX(-3px)}90%{transform:translateX(3px)}}
.shake{animation:shake .45s ease;}
@keyframes fadeInUp{from{opacity:0;transform:translateY(28px)}to{opacity:1;transform:translateY(0)}}
@keyframes appEnter{from{opacity:0;transform:scale(.98)}to{opacity:1;transform:scale(1)}}
.app-entering{animation:appEnter .4s ease forwards;}

/* ── ROLE TAGS ── */
.role-tag{font-family:var(--mono);font-size:10px;padding:4px 11px;border-radius:20px;letter-spacing:1.5px;margin-left:8px;font-weight:500;}
.tag-audio{background:rgba(139,26,26,.12);color:#8b1a1a;border:1px solid rgba(139,26,26,.3);}
.tag-recep{background:rgba(45,90,39,.12);color:#2d5a27;border:1px solid rgba(45,90,39,.3);}
.tag-tec{background:rgba(26,58,107,.12);color:#1a3a6b;border:1px solid rgba(26,58,107,.3);}
.logout-btn{font-family:var(--mono);font-size:10px;letter-spacing:1.5px;padding:6px 13px;border-radius:6px;
  border:1px solid rgba(255,255,255,.3);background:transparent;color:rgba(255,255,255,.8);cursor:pointer;transition:all .2s;}
.logout-btn:hover{border-color:#c8a84b;color:#c8a84b;}

/* ════════ PANTALLA BIENVENIDA CLÍNICA 3D ════════ */
#welcome-screen{
  position:fixed;inset:0;z-index:10000;
  display:flex;align-items:center;justify-content:center;
  background:linear-gradient(135deg,#eef2eb 0%,#ffffff 45%,#e8ede4 100%);
  overflow:hidden;font-family:'DM Sans',sans-serif;
}
/* partículas de fondo */
#wlc-canvas{position:absolute;inset:0;width:100%;height:100%;pointer-events:none;}
/* contenido principal */
.wlc-wrap{position:relative;z-index:2;display:flex;align-items:center;justify-content:center;
  width:100%;height:100%;padding:20px;}
.wlc-left{flex:1;max-width:520px;padding-right:48px;}
.wlc-right{flex:0 0 380px;display:flex;align-items:center;justify-content:center;}
/* logo */
.wlc-logo{font-family:'JetBrains Mono',monospace;font-size:clamp(36px,5vw,58px);
  font-weight:800;letter-spacing:6px;line-height:1;margin-bottom:10px;}
.wlc-logo .wl-a{color:#8b1a1a;}
.wlc-logo .wl-b{color:#2d5a27;}
.wlc-badge{display:inline-flex;align-items:center;gap:8px;
  font-family:'JetBrains Mono',monospace;font-size:10px;color:#8b1a1a;letter-spacing:3px;
  border:1.5px solid rgba(200,168,75,.6);padding:4px 16px;border-radius:20px;
  background:rgba(200,168,75,.1);margin-bottom:22px;}
.wlc-badge span{color:rgba(0,119,204,.4);}
.wlc-title{font-size:clamp(14px,2vw,18px);color:#8b1a1a;font-weight:700;
  line-height:1.4;margin-bottom:8px;}
.wlc-subtitle{font-size:14px;color:#5a7490;line-height:1.7;margin-bottom:32px;}
/* features */
.wlc-feats{display:flex;flex-direction:column;gap:10px;margin-bottom:36px;}
.wlc-feat{display:flex;align-items:center;gap:14px;padding:13px 18px;
  background:#ffffff;border:1.5px solid #cdd6c4;border-radius:12px;
  cursor:default;transition:all .22s;
  box-shadow:0 2px 8px rgba(45,90,39,.06);}
.wlc-feat:hover{border-color:#c8a84b;transform:translateX(6px);
  box-shadow:0 4px 18px rgba(200,168,75,.18);}
.wlc-feat-icon{font-size:26px;flex-shrink:0;width:42px;height:42px;
  display:flex;align-items:center;justify-content:center;
  background:linear-gradient(135deg,#eef2eb,#dce8d8);border-radius:10px;}
.wlc-feat-text{}
.wlc-feat-name{font-family:'JetBrains Mono',monospace;font-size:10px;
  font-weight:700;color:#8b1a1a;letter-spacing:1.5px;text-transform:uppercase;}
.wlc-feat-desc{font-size:12px;color:#5a7490;margin-top:2px;line-height:1.4;}
/* botón */
.wlc-enter{font-family:'JetBrains Mono',monospace;font-size:12px;font-weight:700;
  letter-spacing:3px;padding:15px 44px;border-radius:10px;
  border:none;background:linear-gradient(135deg,#8b1a1a,#8b1a1a);
  color:#ffffff;cursor:pointer;transition:all .25s;text-transform:uppercase;
  box-shadow:0 6px 22px rgba(139,26,26,.35);}
.wlc-enter:hover{transform:translateY(-3px);
  box-shadow:0 10px 30px rgba(139,26,26,.45);
  background:linear-gradient(135deg,#c8a84b,#a87830);color:#8b1a1a;}
/* canvas 3D auricular */
#ear3d{border-radius:20px;background:transparent;}
/* animaciones de entrada */
@keyframes wlcFadeUp{from{opacity:0;transform:translateY(28px)}to{opacity:1;transform:translateY(0)}}
.wlc-left > *{opacity:0;animation:wlcFadeUp .6s cubic-bezier(.16,1,.3,1) forwards;}
.wlc-logo{animation-delay:.1s!important;}
.wlc-badge{animation-delay:.2s!important;}
.wlc-title{animation-delay:.3s!important;}
.wlc-subtitle{animation-delay:.38s!important;}
.wlc-feats{animation-delay:.46s!important;}
.wlc-enter{animation-delay:.58s!important;}
.wlc-right{opacity:0;animation:wlcFadeUp .8s .3s cubic-bezier(.16,1,.3,1) forwards;}
@media(max-width:780px){
  .wlc-wrap{flex-direction:column;text-align:center;padding:24px 20px;}
  .wlc-left{padding-right:0;max-width:100%;}
  .wlc-right{display:none;}
  .wlc-feat:hover{transform:none;}
}

/* ════ MARCA DE AGUA UMNG — logo real ════ */
/* Esquina inferior derecha — discreta pero visible */
.umng-watermark{
  position:fixed;
  bottom:20px;right:24px;
  z-index:5;
  opacity:0.18;
  pointer-events:none;
  transition:opacity .4s;
  filter:grayscale(20%);
}
.umng-watermark:hover{opacity:0.38;}
.umng-wm-inner{
  display:flex;flex-direction:column;align-items:center;gap:5px;
}
.umng-wm-logo{
  width:72px;height:auto;
  display:block;
}
.umng-wm-text{
  font-family:'JetBrains Mono',monospace;
  font-size:6.5px;letter-spacing:1.8px;
  color:#8b1a1a;text-transform:uppercase;
  text-align:center;line-height:1.6;
  font-weight:700;
}
/* Fondo central — muy tenue */
.tab-panel::before{
  content:'';
  position:fixed;
  top:50%;left:50%;
  transform:translate(-50%,-50%);
  width:260px;height:200px;
  background-image:url("data:image/png;base64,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");
  background-repeat:no-repeat;
  background-size:contain;
  background-position:center;
  opacity:0.03;
  pointer-events:none;
  z-index:0;
  filter:grayscale(40%);
}
</style></head><body>

<!-- ── PANTALLA DE BIENVENIDA CLÍNICA 3D ── -->
<div id="welcome-screen">
  <canvas id="wlc-canvas"></canvas>
  <div class="wlc-wrap">
    <!-- IZQUIERDA: texto + features -->
    <div class="wlc-left">
      <div class="wlc-logo"><span class="wl-a">AUDIO</span><span class="wl-b">SCOPE</span></div>
      <div class="wlc-badge">PRO v3 <span>·</span> ESP32</div>
      <div class="wlc-title">UMNG · Ing. BMD — Procesamiento de Señales<br>Estudiante: Daniel Felipe Silva Salguero</div>
      <div class="wlc-subtitle">Sistema de Audiometría Digital · Portátil y autónomo.<br>Evalúa umbrales auditivos sin conexión a internet desde un ESP32.</div>
      <div class="wlc-feats">
        <div class="wlc-feat"><div class="wlc-feat-icon">🎧</div><div class="wlc-feat-text"><div class="wlc-feat-name">Audiometría Tonal</div><div class="wlc-feat-desc">Evaluación de umbrales auditivos por frecuencia</div></div></div>
        <div class="wlc-feat"><div class="wlc-feat-icon">📊</div><div class="wlc-feat-text"><div class="wlc-feat-name">Audiograma Visual</div><div class="wlc-feat-desc">Gráfica clínica con símbolos estándar en tiempo real</div></div></div>
        <div class="wlc-feat"><div class="wlc-feat-icon">🗂️</div><div class="wlc-feat-text"><div class="wlc-feat-name">Gestión de Pacientes</div><div class="wlc-feat-desc">Base de datos con historial y expediente clínico</div></div></div>
        <div class="wlc-feat"><div class="wlc-feat-icon">📋</div><div class="wlc-feat-text"><div class="wlc-feat-name">Informes en PDF</div><div class="wlc-feat-desc">Generación automática de reportes audiológicos</div></div></div>
        <div class="wlc-feat"><div class="wlc-feat-icon">📡</div><div class="wlc-feat-text"><div class="wlc-feat-name">Sin Internet</div><div class="wlc-feat-desc">Funciona 100% autónomo vía red WiFi local ESP32</div></div></div>
      </div>
      <button class="wlc-enter" onclick="showLogin()">INGRESAR AL SISTEMA →</button>
    </div>
    <!-- DERECHA: visor 3D interactivo -->
    <div class="wlc-right">
      <canvas id="ear3d" width="340" height="380"></canvas>
    </div>
  </div>
</div>

<!-- ── PANTALLA DE LOGIN ── -->
<div id="login-screen" style="display:none;">
  <canvas id="login-canvas"></canvas>
  <div class="login-scene">
    <div class="login-grid-lines"></div>
  </div>
  <div class="login-box" style="animation:fadeInUp .5s cubic-bezier(.16,1,.3,1) forwards;">
    <div class="login-header">
      <div class="login-logo">
        <span class="ll">AUDIO</span><span class="ls">SCOPE</span><span class="lv">PRO v3</span>
      </div>
      <div class="login-subtitle" id="login-inst">SISTEMA DE AUDIOMETRÍA — Selecciona tu rol</div>
    </div>

    <div class="login-step"><span class="step-num" id="sn1">1</span>ROL</div>
    <div class="login-roles">
      <div class="role-btn" id="rb-audio" onclick="selRole('audiólogo')">
        <span class="role-icon">🩺</span>
        <div class="role-name">Audiólogo</div>
        <div class="role-access">Examen<br>Pacientes<br>Expediente</div>
      </div>
      <div class="role-btn" id="rb-recep" onclick="selRole('recepcionista')">
        <span class="role-icon">👩‍💼</span>
        <div class="role-name">Recepción</div>
        <div class="role-access">Registro<br>Pacientes<br>&nbsp;</div>
      </div>
      <div class="role-btn" id="rb-tec" onclick="selRole('técnico')">
        <span class="role-icon">🔧</span>
        <div class="role-name">Técnico</div>
        <div class="role-access">Calibración<br>&nbsp;<br>&nbsp;</div>
      </div>
    </div>

    <div class="login-step"><span class="step-num" id="sn2">2</span>CONTRASEÑA</div>
    <div class="login-pw-section" id="pw-section">
      <div class="pw-field-wrap" id="pw-wrap">
        <div class="pw-inner">
          <span class="pw-icon" id="pw-icon">&#128273;</span>
          <input type="password" id="pw-input" placeholder="Ingresa tu contrase&#241;a..."
            oninput="onPwInput(this.value)"
            onfocus="document.getElementById('pw-wrap').classList.add('focused')"
            onblur="document.getElementById('pw-wrap').classList.remove('focused')"
            onkeydown="if(event.key==='Enter')doLogin()">
          <button class="pw-eye" id="pw-eye-btn" onclick="togglePw()">&#128065;</button>
        </div>
        <div class="pw-dots" id="pw-dots"></div>
      </div>
    </div>
    <div class="login-err" id="login-err"></div>
    <button class="login-enter btn-default" id="login-enter-btn" onclick="doLogin()">SELECCIONA UN ROL</button>
  </div>
</div>

<!-- ── APP PRINCIPAL (oculta hasta login) ── -->
<!-- ── MARCA DE AGUA UMNG — logo real ── -->
<div class="umng-watermark" id="umng-wm">
  <div class="umng-wm-inner">
    <img class="umng-wm-logo" src="data:image/png;base64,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" alt="UMNG">
    <div class="umng-wm-text">Universidad Militar<br>Nueva Granada</div>
  </div>
</div>

<div id="app" style="display:none;">
<header>
  <div class="logo">AUDIO<span>SCOPE</span><span class="logo-badge">PRO v3</span></div>
  <div class="hbar">
    <span style="display:flex;align-items:center;gap:5px;"><span class="ws-dot" id="wsd"></span><span id="wst">WS</span></span>
    <span style="display:flex;align-items:center;gap:5px;"><span class="dot-g"></span>ONLINE</span>
    <span id="calb" style="font-family:var(--mono);font-size:10px;color:var(--dim);">CAL:DEFAULT</span>
    <span id="clk" style="font-family:var(--mono);font-size:11px;color:var(--dim2);"></span>
    <span id="role-label"></span>
    <button class="logout-btn" onclick="doLogout()">⏻ SALIR</button>
  </div>
</header>
<div class="tabs" id="tabs-bar">
  <div class="tab active" id="tab-btn-exam" onclick="T('exam')">🎧 EXAMEN</div>
  <div class="tab" id="tab-btn-cal" onclick="T('cal')">⚙️ CALIBRACIÓN</div>
  <div class="tab" id="tab-btn-db" onclick="T('db')">🗂️ PACIENTES</div>
  <div class="tab" id="tab-btn-hist" onclick="T('hist')">📋 EXPEDIENTE</div>
</div>
)rawliteral";

const char HTML_2[] PROGMEM = R"rawliteral(
<div class="tab-panel active" id="tab-exam">
  <div class="espbar">
    <span style="font-family:var(--mono);font-size:10px;color:var(--dim);letter-spacing:2px;">ESP32</span>
    <span style="font-family:var(--mono);font-size:10px;color:var(--dim);"><span class="phys-dot" id="pr"></span>GPIO 13 OD</span>
    <span style="font-family:var(--mono);font-size:10px;color:var(--dim);"><span class="phys-dot" id="pl"></span>GPIO 15 OI</span>
    <span style="font-family:var(--mono);font-size:10px;color:var(--dim);">Tiempo:</span>
    <input type="number" id="tsec" value="4" min="1" max="10" style="width:52px;font-size:12px;padding:6px 8px;">
    <span style="font-family:var(--mono);font-size:10px;color:var(--dim);">seg</span>
    <button class="btn btn-r" onclick="mT('right')">▶ OD</button>
    <button class="btn btn-l" onclick="mT('left')">▶ OI</button>
    <div style="margin-left:auto;display:flex;align-items:center;gap:8px;">
      <span style="font-family:var(--mono);font-size:10px;color:var(--dim);">Paciente:</span>
      <span id="apn" style="font-family:var(--mono);font-size:11px;color:var(--right);font-weight:500;">— Sin seleccionar —</span>
    </div>
  </div>
  <div class="card">
    <div class="stitle">Datos del paciente <span id="pid-b"></span></div>
    <div class="g4" style="margin-bottom:12px;">
      <div class="fg"><label class="fl">Nombre</label><input type="text" id="pname" placeholder="Nombre completo"></div>
      <div class="fg"><label class="fl">Edad</label><input type="number" id="page" placeholder="Años" min="1" max="120"></div>
      <div class="fg"><label class="fl">Género</label><select id="pgender"><option>Masculino</option><option>Femenino</option><option>Otro</option></select></div>
      <div class="fg"><label class="fl">Observaciones</label><input type="text" id="pnotes" placeholder="Antecedentes..."></div>
    </div>
    <div style="display:flex;gap:14px;flex-wrap:wrap;">
      <div class="fg" style="flex:1;min-width:150px;"><label class="fl">Fecha</label><input type="date" id="pdate"></div>
      <div class="fg" style="flex:1;min-width:150px;"><label class="fl">Profesional</label><input type="text" id="pdoc" placeholder="Daniel Felipe Silva Salguero"></div>
      <div class="fg" style="flex:1;min-width:150px;"><label class="fl">Institución</label><input type="text" id="pinst" placeholder="UMNG · Ing. BMD"></div>
    </div>
  </div>
  <div class="ears">
    <div class="epanel er" id="ep-r">
      <div class="cdwrap" id="cd-r"><div class="cdring"><svg viewBox="0 0 36 36" width="42" height="42"><circle class="ringbg" cx="18" cy="18" r="15.9"/><circle class="ringR" id="ring-r" cx="18" cy="18" r="15.9"/></svg><div class="cdnum cr" id="cdn-r">4</div></div></div>
      <div class="etitle">Oído Derecho <span class="badge">OD</span></div>
      <div class="sgroup"><div class="shead"><span class="sname">Frecuencia</span><span class="sval" id="fv-r">1000 Hz</span></div><input type="range" id="fr-r" min="0" max="7" value="2" step="1" oninput="sFR(this.value)"></div>
      <div class="fgrid" id="fg-r"></div>
      <div class="sgroup"><div class="shead"><span class="sname">Intensidad</span><span class="sval" id="dv-r">50 dB HL</span></div><input type="range" id="dr-r" min="-20" max="120" value="50" step="5" oninput="sDR(this.value)"></div>
      <div class="arow">
        <button class="abtn abtn-pr" id="pb-r" onmousedown="sE('right')" onmouseup="sT('right')">▶ EMITIR OD</button>
        <button class="abtn abtn-cancel" onclick="cE('right')">✕ CANCELAR</button>
      </div>
      <button class="respbtn respbtn-r" id="rb-r" onclick="pR('right')">👂 ESCUCHO — OD</button>
      <button class="btn btn-r" id="mask-r" onclick="tMask('right')" style="width:100%;margin-top:9px;font-size:11px;">⬜ ENMASCARAR OD</button>
    </div>
    <div class="epanel el" id="ep-l">
      <div class="cdwrap" id="cd-l"><div class="cdring"><svg viewBox="0 0 36 36" width="42" height="42"><circle class="ringbg" cx="18" cy="18" r="15.9"/><circle class="ringL" id="ring-l" cx="18" cy="18" r="15.9"/></svg><div class="cdnum cl" id="cdn-l">4</div></div></div>
      <div class="etitle">Oído Izquierdo <span class="badge">OI</span></div>
      <div class="sgroup"><div class="shead"><span class="sname">Frecuencia</span><span class="sval" id="fv-l">1000 Hz</span></div><input type="range" id="fr-l" min="0" max="7" value="2" step="1" oninput="sFL(this.value)"></div>
      <div class="fgrid" id="fg-l"></div>
      <div class="sgroup"><div class="shead"><span class="sname">Intensidad</span><span class="sval" id="dv-l">50 dB HL</span></div><input type="range" id="dr-l" min="-20" max="120" value="50" step="5" oninput="sDL(this.value)"></div>
      <div class="arow">
        <button class="abtn abtn-pl" id="pb-l" onmousedown="sE('left')" onmouseup="sT('left')">▶ EMITIR OI</button>
        <button class="abtn abtn-cancel" onclick="cE('left')">✕ CANCELAR</button>
      </div>
      <button class="respbtn respbtn-l" id="rb-l" onclick="pR('left')">👂 ESCUCHO — OI</button>
      <button class="btn btn-l" id="mask-l" onclick="tMask('left')" style="width:100%;margin-top:9px;font-size:11px;">⬜ ENMASCARAR OI</button>
    </div>
  </div>
  <div class="waves">
    <div class="wpanel"><div class="stitle">Onda OD</div><canvas id="wc-r" height="70"></canvas></div>
    <div class="wpanel"><div class="stitle">Onda OI</div><canvas id="wc-l" height="70"></canvas></div>
  </div>
  <div class="card">
    <div style="display:flex;justify-content:space-between;align-items:center;margin-bottom:18px;flex-wrap:wrap;gap:10px;">
      <div class="stitle" style="margin:0;">Audiograma</div>
      <div style="display:flex;gap:8px;flex-wrap:wrap;">
        <button class="btn btn-g" onclick="svS()">💾 GUARDAR SESIÓN</button>
        <button class="btn btn-p" onclick="gI()">📋 INFORME</button>
        <button class="btn btn-x" onclick="clA()">🗑 LIMPIAR</button>
      </div>
    </div>
    <div class="g2">
      <div style="position:relative;"><canvas class="ag" id="ch-r" height="290"></canvas><div id="tt-r" style="position:absolute;pointer-events:none;background:var(--surface2);border:1px solid var(--border);border-radius:6px;padding:5px 9px;font-family:var(--mono);font-size:11px;color:var(--text);display:none;z-index:10;white-space:nowrap;box-shadow:var(--sh);"></div></div>
      <div style="position:relative;"><canvas class="ag" id="ch-l" height="290"></canvas><div id="tt-l" style="position:absolute;pointer-events:none;background:var(--surface2);border:1px solid var(--border);border-radius:6px;padding:5px 9px;font-family:var(--mono);font-size:11px;color:var(--text);display:none;z-index:10;white-space:nowrap;box-shadow:var(--sh);"></div></div>
    </div>
    <table class="dtbl">
      <thead><tr><th>Hz</th><th>250</th><th>500</th><th>1k</th><th>2k</th><th>3k</th><th>4k</th><th>6k</th><th>8k</th></tr></thead>
      <tbody>
        <tr id="tr-r"><td style="color:var(--right);font-weight:600;">OD</td><td class="ve">—</td><td class="ve">—</td><td class="ve">—</td><td class="ve">—</td><td class="ve">—</td><td class="ve">—</td><td class="ve">—</td><td class="ve">—</td></tr>
        <tr id="tr-l"><td style="color:var(--left);font-weight:600;">OI</td><td class="ve">—</td><td class="ve">—</td><td class="ve">—</td><td class="ve">—</td><td class="ve">—</td><td class="ve">—</td><td class="ve">—</td><td class="ve">—</td></tr>
      </tbody>
    </table>
  </div>
  <div class="rbox" id="rbox"></div>
</div>
)rawliteral";

const char HTML_3[] PROGMEM = R"rawliteral(
<div class="tab-panel" id="tab-cal">
  <div class="card">
    <div class="stitle">Módulo de Calibración</div>
    <p style="color:var(--text2);font-size:13px;line-height:1.8;margin-bottom:20px;">Corrige la diferencia entre dB HL en pantalla y dB SPL reales de tu equipo. Necesitas un <strong style="color:var(--yellow);">sonómetro calibrado</strong> para una calibración precisa. Sin sonómetro puedes usar la calibración subjetiva.</p>
    <div class="cal-st idle" id="cst"><span>⏸</span><span id="cst-t">Sin tono activo.</span></div>
    <div class="g3" style="margin-bottom:20px;">
      <div class="fg"><label class="fl">Frecuencia</label><select id="cfs" onchange="uCT()"><option value="250">250 Hz</option><option value="500">500 Hz</option><option value="1000" selected>1000 Hz</option><option value="2000">2000 Hz</option><option value="3000">3000 Hz</option><option value="4000">4000 Hz</option><option value="6000">6000 Hz</option><option value="8000">8000 Hz</option></select></div>
      <div class="fg"><label class="fl">Nivel de prueba (dB HL)</label><input type="number" id="crd" value="70" min="0" max="110" step="5" oninput="uCT()"></div>
      <div class="fg"><label class="fl">Importante</label><p style="font-family:var(--mono);font-size:10px;color:var(--orange);padding:8px 0;line-height:1.6;">⚠️ Mantén el volumen del sistema FIJO durante toda la calibración.</p></div>
    </div>
    <div style="display:flex;gap:9px;margin-bottom:24px;flex-wrap:wrap;">
      <button class="btn btn-y" id="cpb" onclick="tCT()">▶ EMITIR TONO PRUEBA</button>
      <button class="btn btn-r" onclick="rCal()">↺ RESTAURAR</button>
      <button class="btn btn-g" onclick="sCal()">💾 GUARDAR</button>
    </div>
    <div class="stitle">Correcciones por frecuencia (dB)</div>
    <p style="font-family:var(--mono);font-size:10px;color:var(--dim);margin-bottom:14px;line-height:1.7;">Emite tono → mide con sonómetro → escribe (dB_deseado − dB_leído). Ej: quieres 70, sonómetro marca 65 → corrección = +5</p>
    <div class="cal-grid" id="cgrid"></div>
    <div class="sep"></div>
    <div class="stitle">Estado actual</div>
    <div id="csum" style="font-family:var(--mono);font-size:11px;color:var(--dim);line-height:2.2;"></div>
  </div>
</div>
<div class="tab-panel" id="tab-db">
  <div style="display:grid;grid-template-columns:repeat(4,1fr);gap:14px;margin-bottom:20px;">
    <div class="stat"><div class="sv" id="st-t">0</div><div class="sl">PACIENTES</div></div>
    <div class="stat"><div class="sv" id="st-s" style="color:var(--purple);">0</div><div class="sl">SESIONES</div></div>
    <div class="stat"><div class="sv" id="st-d" style="color:var(--green);">0</div><div class="sl">HOY</div></div>
    <div class="stat"><div class="sv" id="st-a" style="color:var(--left);">0</div><div class="sl">CON HIPOACUSIA</div></div>
  </div>
  <div class="g2" style="align-items:start;">
    <div>
      <div style="display:flex;gap:9px;margin-bottom:14px;flex-wrap:wrap;">
        <button class="btn btn-sg" onclick="sNP()">+ NUEVO PACIENTE</button>
        <button class="btn btn-y" onclick="expAll()">⬇ EXPORTAR</button>
        <label class="btn btn-p" style="cursor:pointer;">⬆ IMPORTAR<input type="file" accept=".json" onchange="impJSON(event)" style="display:none;"></label>
        <button class="btn btn-r" onclick="migrateLocalToESP32()" title="Migrar datos guardados en este navegador al ESP32">🔄 MIGRAR LOCAL→ESP32</button>
      </div>
      <div class="sb"><span class="sb-ic">🔍</span><input type="text" id="srch" placeholder="Buscar nombre o ID..." oninput="rPL()"></div>
      <div style="display:flex;gap:8px;margin-bottom:14px;flex-wrap:wrap;">
        <select id="fd" onchange="rPL()" style="flex:1;font-size:11px;padding:8px;"><option value="">Todos los diagnósticos</option><option>Normal</option><option>Leve</option><option>Moderada</option><option>Moderada-Severa</option><option>Severa</option><option>Profunda</option><option value="Pendiente">Sin diagnóstico</option></select>
        <select id="fs" onchange="rPL()" style="flex:1;font-size:11px;padding:8px;"><option value="recent">Más reciente</option><option value="alpha">Alfabético</option><option value="sessions">Más sesiones</option></select>
      </div>
      <div id="plist" class="ga"></div>
    </div>
    <div id="pdp"><div class="empty"><div class="ic">👤</div><p style="color:var(--dim);">Selecciona un paciente</p></div></div>
  </div>
</div>
<div class="tab-panel" id="tab-hist">
  <div id="hcont"><div class="empty"><div class="ic">📋</div><p style="color:var(--dim);">Selecciona un paciente desde Pacientes</p><button class="btn btn-r" onclick="T('db')" style="margin-top:14px;">IR A PACIENTES</button></div></div>
</div>
<div class="modal-bg" id="modal-p">
  <div class="modal">
    <h3>➕ Nuevo Paciente</h3>
    <div class="mr"><label class="fl">Nombre completo *</label><input type="text" id="mn" placeholder="Apellidos, Nombre"></div>
    <div class="g2"><div class="mr"><label class="fl">Fecha nacimiento</label><input type="date" id="mb"></div><div class="mr"><label class="fl">Género</label><select id="mg"><option>Masculino</option><option>Femenino</option><option>Otro</option></select></div></div>
    <div class="mr"><label class="fl">Documento</label><input type="text" id="md" placeholder="Cédula / DNI"></div>
    <div class="mr"><label class="fl">Teléfono</label><input type="text" id="mph" placeholder="+57..."></div>
    <div class="mr"><label class="fl">Email</label><input type="text" id="me" placeholder="correo@..."></div>
    <div class="mr"><label class="fl">Antecedentes médicos</label><textarea id="mh" placeholder="Enfermedades, cirugías, medicamentos..."></textarea></div>
    <div class="mr"><label class="fl">Motivo de consulta</label><textarea id="mrc" placeholder="¿Por qué consulta?"></textarea></div>
    <div class="mb"><button class="btn btn-x" onclick="cM('modal-p')">Cancelar</button><button class="btn btn-sg" onclick="crP()">Crear Paciente</button></div>
  </div>
</div>
</div><!-- fin #app -->
)rawliteral";

const char HTML_4[] PROGMEM = R"rawliteral(
<script>
const FREQS=[250,500,1000,2000,3000,4000,6000,8000];
const FIDX={250:0,500:1,1000:2,2000:3,3000:4,4000:5,6000:6,8000:7};
const GRADES=['Normal','Leve','Moderada','Moderada-Severa','Severa','Profunda'];
const ISO={250:14.5,500:3.5,1000:0,2000:-1,3000:-2,4000:-3,6000:2,8000:12};
let cal=JSON.parse(localStorage.getItem('asc_cal')||'null')||{250:0,500:0,1000:0,2000:0,3000:0,4000:0,6000:0,8000:0};
let calOn=false,calOsc=null,calGn=null;
let actx=null,oscs={},gains={};
let wA={right:null,left:null},wP={right:0,left:0};
let CD={right:new Array(8).fill(null),left:new Array(8).fill(null)};
let maskOn={right:false,left:false};
let maskNodes={right:null,left:null}; // {src, filter, gain}
let cF={right:1000,left:1000},cD={right:50,left:50};
let eOn={right:false,left:false},cdR={right:null,left:null},ctOn={right:false,left:false};
let ws=null,aPID=null;

// ═══════════════════════════════════════════
// SISTEMA DE ROLES Y CONTRASEÑAS
const ROLES={
  'audiólogo':    { pass:'audio123',   tabs:['exam','db','hist'],       tag:'tag-audio', label:'🩺 AUDIÓLOGO'   },
  'recepcionista':{ pass:'recep123',   tabs:['db'],                     tag:'tag-recep', label:'👩‍💼 RECEPCIÓN'   },
  'técnico':      { pass:'tecnico123', tabs:['cal'],                    tag:'tag-tec',   label:'🔧 TÉCNICO'     }
};
// ═══════════════════════════════════════════

let currentRole=null,selRoleName=null;

function selRole(name){
  selRoleName=name;
  document.querySelectorAll('.role-btn').forEach(b=>b.classList.remove('sel-audio','sel-recep','sel-tec'));
  const clsMap={'audiólogo':'sel-audio','recepcionista':'sel-recep','técnico':'sel-tec'};
  const idMap={'audiólogo':'rb-audio','recepcionista':'rb-recep','técnico':'rb-tec'};
  const colorMap={'audiólogo':'audio','recepcionista':'recep','técnico':'tec'};
  const labelMap={'audiólogo':'Bienvenido, Audiólogo','recepcionista':'Bienvenida, Recepción','técnico':'Bienvenido, Técnico'};
  document.getElementById(idMap[name]).classList.add(clsMap[name]);
  const pwSec=document.getElementById('pw-section');
  pwSec.classList.add('show');
  const inp=document.getElementById('pw-input');
  inp.value='';
  setPwColor(name);
  setTimeout(()=>inp.focus(),400);
  const btn=document.getElementById('login-enter-btn');
  btn.className='login-enter btn-'+colorMap[name];
  btn.textContent='INGRESAR →';
  document.getElementById('login-inst').textContent=labelMap[name]+' — ingresa tu contraseña';
  document.getElementById('sn1').classList.add('done');
  document.getElementById('sn1').textContent='✓';
  document.getElementById('login-err').textContent='';
}
function togglePw(){
  const i=document.getElementById('pw-input');
  const btn=document.getElementById('pw-eye-btn');
  if(i.type==='password'){i.type='text';btn.textContent='🙈';}
  else{i.type='password';btn.textContent='👁';}
}
// pw-dots: show one dot per char typed, up to 12
function onPwInput(val){
  const wrap=document.getElementById('pw-dots');
  const max=12,len=Math.min(val.length,max);
  wrap.innerHTML='';
  for(let i=0;i<max;i++){
    const d=document.createElement('span');
    d.className='pw-dot'+(i<len?' fill':'');
    wrap.appendChild(d);
  }
}
// set CSS vars on pw-wrap based on role color
function setPwColor(role){
  const wrap=document.getElementById('pw-wrap');
  const icon=document.getElementById('pw-icon');
  const map={
    'audiólogo':    {c:'rgba(251,113,133,.7)',  g:'rgba(251,113,133,.15)',  ic:'🩺'},
    'recepcionista':{c:'rgba(167,139,250,.7)', g:'rgba(167,139,250,.15)', ic:'👩\u200d💼'},
    'técnico':      {c:'rgba(251,146,60,.7)',  g:'rgba(251,146,60,.15)',  ic:'🔧'}
  };
  const m=map[role]||{c:'rgba(251,113,133,.7)',g:'rgba(251,113,133,.15)',ic:'🔑'};
  wrap.style.setProperty('--pw-color',m.c);
  wrap.style.setProperty('--pw-glow',m.g);
  if(icon)icon.textContent=m.ic;
  // init dots empty
  onPwInput('');
}
function doLogin(){
  if(!selRoleName){
    document.querySelector('.login-roles').classList.add('shake');
    setTimeout(()=>document.querySelector('.login-roles').classList.remove('shake'),500);
    document.getElementById('login-err').textContent='Selecciona un rol primero.';
    return;
  }
  const pw=document.getElementById('pw-input').value;
  const role=ROLES[selRoleName];
  if(pw!==role.pass){
    const box=document.getElementById('pw-section');
    box.classList.add('shake');
    setTimeout(()=>box.classList.remove('shake'),500);
    document.getElementById('login-err').textContent='⚠ Contraseña incorrecta';
    document.getElementById('pw-input').value='';
    onPwInput('');
    document.getElementById('pw-input').focus();
    return;
  }
  currentRole=selRoleName;
  const loginScreen=document.getElementById('login-screen');
  loginScreen.style.transition='opacity .35s ease';
  loginScreen.style.opacity='0';
  setTimeout(()=>{
    loginScreen.style.display='none';
    const app=document.getElementById('app');
    app.style.display='block';
    app.classList.add('app-entering');
    setTimeout(()=>app.classList.remove('app-entering'),400);
  },350);
  document.getElementById('role-label').innerHTML='<span class="role-tag '+role.tag+'">'+role.label+'</span>';
  ['exam','cal','db','hist'].forEach(t=>{
    const btn=document.getElementById('tab-btn-'+t);
    if(btn)btn.style.display=role.tabs.includes(t)?'':'none';
  });
  T(role.tabs[0]);
  initApp();
}
function doLogout(){
  currentRole=null;selRoleName=null;
  document.getElementById('pw-input').value='';
  document.getElementById('pw-input').type='password';
  document.getElementById('pw-eye-btn').textContent='👁';
  document.getElementById('login-err').textContent='';
  const dots=document.getElementById('pw-dots');if(dots)dots.innerHTML='';
  const icon=document.getElementById('pw-icon');if(icon)icon.textContent='🔑';
  document.getElementById('login-inst').textContent='SISTEMA DE AUDIOMETRÍA — Selecciona tu rol';
  document.querySelectorAll('.role-btn').forEach(b=>b.classList.remove('sel-audio','sel-recep','sel-tec'));
  document.getElementById('pw-section').classList.remove('show');
  document.getElementById('sn1').classList.remove('done');document.getElementById('sn1').textContent='1';
  const btn=document.getElementById('login-enter-btn');
  btn.className='login-enter btn-default';btn.textContent='SELECCIONA UN ROL';
  const app=document.getElementById('app');
  app.style.transition='opacity .25s';app.style.opacity='0';
  setTimeout(()=>{
    app.style.display='none';app.style.opacity='1';app.style.transition='';
    const ls=document.getElementById('login-screen');
    ls.style.opacity='0';ls.style.display='flex';
    setTimeout(()=>{ls.style.transition='opacity .3s';ls.style.opacity='1';},10);
  },250);
}

// ═══════════════════════════════════════════════════════
// BASE DE DATOS HÍBRIDA — ESP32 (principal) + localStorage (respaldo)
// ═══════════════════════════════════════════════════════
let _dbCache=null;

async function dbLoad(){
  try{
    const r=await fetch('/api/db');
    if(!r.ok)throw new Error('HTTP '+r.status);
    const data=await r.json();
    _dbCache=data;
    localStorage.setItem('asc_db',JSON.stringify(data));
    return data;
  }catch(e){
    console.warn('[DB] ESP32 no disponible, usando localStorage:',e);
    return JSON.parse(localStorage.getItem('asc_db')||'{"patients":[],"sessions":[]}');
  }
}
function dbL(){
  if(_dbCache)return JSON.parse(JSON.stringify(_dbCache));
  return JSON.parse(localStorage.getItem('asc_db')||'{"patients":[],"sessions":[]}');
}
async function dbS(data){
  _dbCache=data;
  localStorage.setItem('asc_db',JSON.stringify(data));
  try{
    const r=await fetch('/api/db',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(data)});
    if(!r.ok)throw new Error();
  }catch(e){fl('⚠ Guardado solo localmente','err');}
}
async function apiSavePatient(p){
  try{
    await fetch('/api/patient',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(p)});
    await refreshDB();
  }catch(e){console.warn('[DB] Error guardando paciente:',e);}
}
async function apiSaveSession(s){
  try{
    await fetch('/api/session',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(s)});
    await refreshDB();
  }catch(e){console.warn('[DB] Error guardando sesión:',e);}
}
async function apiDeletePatient(id){
  try{await fetch('/api/patient?id='+id,{method:'DELETE'});await refreshDB();}
  catch(e){console.warn('[DB] Error borrando:',e);}
}
async function apiDeleteSession(id){
  try{await fetch('/api/session?id='+id,{method:'DELETE'});await refreshDB();}
  catch(e){console.warn('[DB] Error borrando sesión:',e);}
}
async function refreshDB(){
  await dbLoad();rPL();uSt();
}
async function migrateLocalToESP32(){
  const local=JSON.parse(localStorage.getItem('asc_db')||'{"patients":[],"sessions":[]}');
  if(!local.patients.length&&!local.sessions.length){fl('No hay datos locales para migrar','err');return;}
  try{
    const r=await fetch('/api/db',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(local)});
    if(!r.ok)throw new Error();
    await refreshDB();
    fl('✓ Migración exitosa — '+local.patients.length+' paciente(s) → ESP32');
  }catch(e){fl('⚠ Error en migración','err');}
}

function nID(){return 'P'+Date.now().toString(36).toUpperCase();}
function nSID(){return 'S'+Date.now().toString(36).toUpperCase();}
function iWS(){
  ws=new WebSocket('ws://'+window.location.host+'/ws');
  ws.onopen=()=>{document.getElementById('wsd').classList.add('ok');document.getElementById('wst').textContent='CONECTADO';};
  ws.onclose=()=>{document.getElementById('wsd').classList.remove('ok');document.getElementById('wst').textContent='PERDIDO';setTimeout(iWS,2000);};
  ws.onmessage=(e)=>{try{hE32(JSON.parse(e.data));}catch(err){}};
}
function hE32(m){
  if(m.type==='btn_press'){fP(m.ear);if(eOn[m.ear])pR(m.ear);}
  if(m.type==='btn_release'){const el=document.getElementById(m.ear==='right'?'pr':'pl');if(el)el.classList.remove('ar','al');}
  if(m.type==='db_updated'&&currentRole){refreshDB();}
  if(m.type==='ping'&&ws.readyState===1)ws.send(JSON.stringify({type:'pong'}));
}
function fP(ear){const el=document.getElementById(ear==='right'?'pr':'pl');el.classList.add(ear==='right'?'ar':'al');setTimeout(()=>el.classList.remove('ar','al'),300);}
function mT(ear){fP(ear);if(eOn[ear])pR(ear);}
window.onload=()=>{
  setInterval(()=>{const el=document.getElementById('clk');if(el)el.textContent=new Date().toLocaleTimeString();},1000);
};
async function initApp(){
  document.getElementById('pdate').value=new Date().toISOString().split('T')[0];
  bFG();bCG();uCS();iCharts();iWS();
  await dbLoad();
  rPL();uSt();
}
function T(id){
  document.querySelectorAll('.tab').forEach((t,i)=>{const ids=['exam','cal','db','hist'];t.classList.toggle('active',ids[i]===id);});
  document.querySelectorAll('.tab-panel').forEach(p=>p.classList.remove('active'));
  document.getElementById('tab-'+id).classList.add('active');
}

function showLogin(){
  const ws=document.getElementById('welcome-screen');
  ws.style.transition='opacity .45s ease';ws.style.opacity='0';
  setTimeout(()=>{
    ws.style.display='none';
    const ls=document.getElementById('login-screen');
    ls.style.display='flex';ls.style.opacity='0';ls.style.transition='opacity .35s ease';
    setTimeout(()=>{ls.style.opacity='1';initLoginCanvas();},10);
  },450);
}

// ══ PARTÍCULAS DE FONDO ══
(function(){
  const cv=document.getElementById('wlc-canvas');
  if(!cv)return;
  const ctx=cv.getContext('2d');
  let W,H,pts=[];
  function resize(){W=cv.width=cv.offsetWidth;H=cv.height=cv.offsetHeight;}
  window.addEventListener('resize',()=>{resize();init();});
  resize();
  function init(){
    pts=[];
    const n=Math.floor(W*H/14000);
    for(let i=0;i<n;i++) pts.push({
      x:Math.random()*W,y:Math.random()*H,
      vx:(Math.random()-.5)*.35,vy:(Math.random()-.5)*.35,
      r:Math.random()*2.2+.8,
      c:`rgba(0,${100+Math.floor(Math.random()*80)},${180+Math.floor(Math.random()*75)},`
    });
  }
  init();
  function drawPts(){
    ctx.clearRect(0,0,W,H);
    for(let i=0;i<pts.length;i++){
      const p=pts[i];
      p.x+=p.vx;p.y+=p.vy;
      if(p.x<0||p.x>W)p.vx*=-1;
      if(p.y<0||p.y>H)p.vy*=-1;
      ctx.beginPath();ctx.arc(p.x,p.y,p.r,0,6.28);
      ctx.fillStyle=p.c+'0.45)';ctx.fill();
      for(let j=i+1;j<pts.length;j++){
        const q=pts[j],dx=p.x-q.x,dy=p.y-q.y,d=Math.sqrt(dx*dx+dy*dy);
        if(d<110){
          ctx.beginPath();ctx.moveTo(p.x,p.y);ctx.lineTo(q.x,q.y);
          ctx.strokeStyle=`rgba(0,119,204,${0.12*(1-d/110)})`;
          ctx.lineWidth=.7;ctx.stroke();
        }
      }
    }
    requestAnimationFrame(drawPts);
  }
  drawPts();
})();

// ══ VISOR 3D AURICULAR INTERACTIVO ══
(function(){
  const cv=document.getElementById('ear3d');
  if(!cv)return;
  const ctx=cv.getContext('2d');
  let W=cv.width,H=cv.height;
  let rotX=0.3,rotY=0.4,rotZ=0;
  let targetX=0.3,targetY=0.4;
  let dragging=false,lastMX=0,lastMY=0;
  let autoRot=true,autoT=0;
  let pulse=0,wave=0;

  // Responder al mouse
  cv.style.cursor='grab';
  cv.addEventListener('mousedown',e=>{dragging=true;autoRot=false;lastMX=e.clientX;lastMY=e.clientY;cv.style.cursor='grabbing';});
  window.addEventListener('mouseup',()=>{if(dragging){dragging=false;cv.style.cursor='grab';setTimeout(()=>autoRot=true,2000);}});
  window.addEventListener('mousemove',e=>{
    if(!dragging)return;
    targetY+=(e.clientX-lastMX)*0.012;
    targetX+=(e.clientY-lastMY)*0.012;
    lastMX=e.clientX;lastMY=e.clientY;
  });
  // Touch
  cv.addEventListener('touchstart',e=>{dragging=true;autoRot=false;lastMX=e.touches[0].clientX;lastMY=e.touches[0].clientY;},{passive:true});
  window.addEventListener('touchend',()=>{if(dragging){dragging=false;setTimeout(()=>autoRot=true,2000);}});
  window.addEventListener('touchmove',e=>{
    if(!dragging)return;
    targetY+=(e.touches[0].clientX-lastMX)*0.012;
    targetX+=(e.touches[0].clientY-lastMY)*0.012;
    lastMX=e.touches[0].clientX;lastMY=e.touches[0].clientY;
  },{passive:true});

  // Proyección 3D
  function project(x,y,z,rx,ry){
    // rotate Y
    let x1=x*Math.cos(ry)-z*Math.sin(ry);
    let z1=x*Math.sin(ry)+z*Math.cos(ry);
    // rotate X
    let y1=y*Math.cos(rx)-z1*Math.sin(rx);
    let z2=y*Math.sin(rx)+z1*Math.cos(rx);
    const fov=320,d=fov/(fov+z2+120);
    return{px:W/2+x1*d,py:H/2+y1*d,d,z:z2};
  }

  function drawAudiometer(rx,ry,pw,wv){
    ctx.clearRect(0,0,W,H);

    // ── Esfera principal (dispositivo) ──
    const C=project(0,0,0,rx,ry);
    const r=72*C.d;
    // sombra
    ctx.beginPath();ctx.ellipse(C.px+8,C.py+8,r*.9,r*.35,0,0,Math.PI*2);
    const sg=ctx.createRadialGradient(C.px+8,C.py+8,0,C.px+8,C.py+8,r*.9);
    sg.addColorStop(0,'rgba(0,80,160,.12)');sg.addColorStop(1,'rgba(0,0,0,0)');
    ctx.fillStyle=sg;ctx.fill();
    // cuerpo
    ctx.beginPath();ctx.arc(C.px,C.py,r,0,Math.PI*2);
    const bg=ctx.createRadialGradient(C.px-r*.3,C.py-r*.3,r*.05,C.px,C.py,r);
    bg.addColorStop(0,'#ffffff');
    bg.addColorStop(0.45,'#ddeeff');
    bg.addColorStop(1,'#aaccee');
    ctx.fillStyle=bg;ctx.fill();
    ctx.strokeStyle='rgba(0,119,204,.25)';ctx.lineWidth=1.5;ctx.stroke();

    // ── Cruz médica pulsante ──
    const ps=22*C.d*(1+pw*.18);
    ctx.fillStyle=`rgba(0,119,204,${0.7+pw*.3})`;
    ctx.fillRect(C.px-ps*.15,C.py-ps*.5,ps*.3,ps);
    ctx.fillRect(C.px-ps*.5,C.py-ps*.15,ps,ps*.3);

    // ── Onda de sonido ──
    for(let arc=1;arc<=3;arc++){
      const ar=(40+arc*28)*C.d;
      const alpha=Math.max(0,.6-arc*.15-wv*(arc*.08));
      ctx.beginPath();
      ctx.arc(C.px,C.py,ar+(wv*arc*5*C.d),Math.PI*1.1,Math.PI*1.9);
      ctx.strokeStyle=`rgba(0,119,204,${alpha})`;
      ctx.lineWidth=(4-arc)*C.d*1.2;ctx.stroke();
      ctx.beginPath();
      ctx.arc(C.px,C.py,ar+(wv*arc*5*C.d),-Math.PI*.1,Math.PI*.1);
      ctx.strokeStyle=`rgba(0,119,204,${alpha})`;
      ctx.lineWidth=(4-arc)*C.d*1.2;ctx.stroke();
    }

    // ── Frecuencias flotantes ──
    const freqLabels=['250Hz','500Hz','1kHz','2kHz','4kHz','8kHz'];
    freqLabels.forEach((lbl,i)=>{
      const angle=-Math.PI/2+(i/(freqLabels.length-1))*Math.PI*1.8+ry*.3;
      const rad=115*C.d;
      const fx=C.px+Math.cos(angle)*rad;
      const fy=C.py+Math.sin(angle)*rad*0.6;
      const fs=10*C.d;
      ctx.font=`bold ${fs}px JetBrains Mono,monospace`;
      ctx.fillStyle=`rgba(0,80,150,${0.4+Math.abs(Math.cos(angle+ry))*.5})`;
      ctx.textAlign='center';ctx.fillText(lbl,fx,fy);
    });

    // ── Partículas orbitando ──
    for(let i=0;i<6;i++){
      const a=autoT*0.8+(i/6)*Math.PI*2;
      const or=90*C.d;
      const ox=C.px+Math.cos(a)*or;
      const oy=C.py+Math.sin(a)*or*.5;
      ctx.beginPath();ctx.arc(ox,oy,3.5*C.d,0,Math.PI*2);
      ctx.fillStyle=`rgba(0,119,204,${0.3+Math.abs(Math.sin(a))*.5})`;
      ctx.fill();
    }

    // ── dB HL label ──
    ctx.font=`bold ${13*C.d}px JetBrains Mono,monospace`;
    ctx.fillStyle=`rgba(0,60,120,.7)`;
    ctx.textAlign='center';
    ctx.fillText('dB HL',C.px,C.py+r+16*C.d);
    ctx.font=`${10*C.d}px DM Sans,sans-serif`;
    ctx.fillStyle='rgba(0,80,160,.5)';
    ctx.fillText('Audiometría Tonal',C.px,C.py+r+30*C.d);
  }

  function animate(){
    if(autoRot) autoT+=0.012;
    if(autoRot){targetY=0.4+Math.sin(autoT)*0.6;targetX=0.25+Math.sin(autoT*.7)*.15;}
    rotX+=(targetX-rotX)*.08;
    rotY+=(targetY-rotY)*.08;
    pulse=(pulse+.04)%(Math.PI*2);
    wave=(wave+.03)%(Math.PI*2);
    drawAudiometer(rotX,rotY,Math.abs(Math.sin(pulse)),Math.abs(Math.sin(wave)));
    if(document.getElementById('welcome-screen') &&
       document.getElementById('welcome-screen').style.display!=='none')
      requestAnimationFrame(animate);
  }
  animate();
})();


// ══ CANVAS 3D LOGIN ══
function initLoginCanvas(){
  const cv=document.getElementById('login-canvas');
  if(!cv||cv._init)return;
  cv._init=true;
  const ctx=cv.getContext('2d');
  let W,H,pts=[],shapes=[];
  function resize(){W=cv.width=cv.offsetWidth;H=cv.height=cv.offsetHeight;initPts();}
  function initPts(){
    pts=[];
    const n=Math.floor(W*H/18000);
    for(let i=0;i<n;i++) pts.push({
      x:Math.random()*W,y:Math.random()*H,
      vx:(Math.random()-.5)*.3,vy:(Math.random()-.5)*.3,
      r:Math.random()*1.8+.6,
      op:Math.random()*.5+.2
    });
    // formas flotantes
    shapes=[];
    for(let i=0;i<8;i++) shapes.push({
      x:Math.random()*W,y:Math.random()*H,
      vx:(Math.random()-.5)*.2,vy:(Math.random()-.5)*.2,
      size:Math.random()*28+14,
      rot:Math.random()*Math.PI*2,
      vrot:(Math.random()-.5)*.008,
      type:Math.floor(Math.random()*3),
      op:Math.random()*.08+.04
    });
  }
  resize();
  window.addEventListener('resize',resize);
  let t=0;
  function draw(){
    if(!document.getElementById('login-screen')||document.getElementById('login-screen').style.display==='none')return;
    ctx.clearRect(0,0,W,H);
    t+=.008;
    // formas flotantes
    shapes.forEach(s=>{
      s.x+=s.vx;s.y+=s.vy;s.rot+=s.vrot;
      if(s.x<-40)s.x=W+40;if(s.x>W+40)s.x=-40;
      if(s.y<-40)s.y=H+40;if(s.y>H+40)s.y=-40;
      ctx.save();ctx.translate(s.x,s.y);ctx.rotate(s.rot);
      ctx.strokeStyle=`rgba(0,100,200,${s.op})`;ctx.lineWidth=1.5;
      ctx.beginPath();
      if(s.type===0){ctx.arc(0,0,s.size,0,Math.PI*2);}
      else if(s.type===1){ctx.rect(-s.size/2,-s.size/2,s.size,s.size);}
      else{ctx.moveTo(0,-s.size);ctx.lineTo(s.size*.86,s.size*.5);ctx.lineTo(-s.size*.86,s.size*.5);ctx.closePath();}
      ctx.stroke();ctx.restore();
    });
    // puntos y líneas
    for(let i=0;i<pts.length;i++){
      const p=pts[i];
      p.x+=p.vx;p.y+=p.vy;
      if(p.x<0||p.x>W)p.vx*=-1;if(p.y<0||p.y>H)p.vy*=-1;
      ctx.beginPath();ctx.arc(p.x,p.y,p.r,0,Math.PI*2);
      ctx.fillStyle=`rgba(0,100,200,${p.op})`;ctx.fill();
      for(let j=i+1;j<pts.length;j++){
        const q=pts[j],dx=p.x-q.x,dy=p.y-q.y,d=Math.sqrt(dx*dx+dy*dy);
        if(d<90){ctx.beginPath();ctx.moveTo(p.x,p.y);ctx.lineTo(q.x,q.y);
          ctx.strokeStyle=`rgba(0,100,200,${.08*(1-d/90)})`;ctx.lineWidth=.6;ctx.stroke();}
      }
    }
    // ondas de sonido suaves de fondo
    for(let i=0;i<3;i++){
      const r=60+i*50+Math.sin(t+i)*15;
      ctx.beginPath();ctx.arc(W*.15,H*.5,r,0,Math.PI*2);
      ctx.strokeStyle=`rgba(0,119,204,${.04-i*.01})`;ctx.lineWidth=1;ctx.stroke();
    }
    requestAnimationFrame(draw);
  }
  draw();
}
function startMaskNoise(ear){
  // Genera ruido de banda estrecha (NBN) en el canal CONTRALATERAL al oído examinado
  const ac=gAC();
  const contralateral=ear==='right'?'left':'right';
  if(maskNodes[ear])return; // ya activo

  // Crear fuente de ruido blanco
  const bufSize=ac.sampleRate*2;
  const buf=ac.createBuffer(1,bufSize,ac.sampleRate);
  const data=buf.getChannelData(0);
  for(let i=0;i<bufSize;i++) data[i]=(Math.random()*2-1);
  const src=ac.createBufferSource();
  src.buffer=buf;src.loop=true;

  // Filtro pasa-banda centrado en la frecuencia del oído examinado (NBN ±1/3 octava)
  const freq=cF[ear];
  const bpf=ac.createBiquadFilter();
  bpf.type='bandpass';
  bpf.frequency.setValueAtTime(freq,ac.currentTime);
  bpf.Q.setValueAtTime(4.0,ac.currentTime); // Q=4 ≈ 1/3 octava

  // Ganancia del enmascaramiento: ~30 dB por encima del umbral estimado del oído opuesto
  const maskDb=Math.min(cD[ear]+30,90);
  const g=ac.createGain();
  g.gain.setValueAtTime(0,ac.currentTime);
  g.gain.linearRampToValueAtTime(
    Math.pow(10,(maskDb-60)/20)*0.025,
    ac.currentTime+0.08
  );

  // Enrutar al canal contralateral usando un ChannelMerger
  const merger=ac.createChannelMerger(2);
  const splitter=ac.createChannelSplitter(1);
  src.connect(bpf);bpf.connect(g);g.connect(splitter);
  // right ear → canal 0, left ear → canal 1
  if(contralateral==='right'){
    g.connect(merger,0,0);
  } else {
    g.connect(merger,0,1);
  }
  merger.connect(ac.destination);
  src.start();
  maskNodes[ear]={src,bpf,gain:g,merger};
}
function stopMaskNoise(ear){
  if(!maskNodes[ear])return;
  const ac=gAC();
  const {src,gain}=maskNodes[ear];
  gain.gain.linearRampToValueAtTime(0,ac.currentTime+0.08);
  setTimeout(()=>{try{src.stop();}catch(e){}},120);
  maskNodes[ear]=null;
}
function tMask(ear){
  maskOn[ear]=!maskOn[ear];
  const id=ear[0],btn=document.getElementById('mask-'+id);
  if(maskOn[ear]){
    btn.textContent=id==='r'?'🔲 ENMASCARADO OD ✓':'🔲 ENMASCARADO OI ✓';
    btn.style.fontWeight='700';
    btn.style.background=id==='r'?'rgba(0,119,204,.15)':'rgba(208,2,27,.15)';
    startMaskNoise(ear);
  } else {
    btn.textContent=id==='r'?'⬜ ENMASCARAR OD':'⬜ ENMASCARAR OI';
    btn.style.fontWeight='';btn.style.background='transparent';
    stopMaskNoise(ear);
  }
}
function bFG(){
  ['right','left'].forEach(ear=>{
    const g=document.getElementById('fg-'+ear[0]);
    FREQS.forEach((f,i)=>{const b=document.createElement('button');b.className='fbtn';b.textContent=f>=1000?f/1000+'k':f;b.onclick=()=>pF(ear,i);g.appendChild(b);});
    pF(ear,2,false);
  });
}
function pF(ear,idx,up=true){
  const id=ear[0];
  document.getElementById('fg-'+id).querySelectorAll('.fbtn').forEach((b,i)=>b.classList.toggle('sel',i===idx));
  cF[ear]=FREQS[idx];
  document.getElementById('fv-'+id).textContent=FREQS[idx]+' Hz';
  if(up)document.getElementById('fr-'+id).value=idx;
  if(oscs[ear])oscs[ear].frequency.setValueAtTime(FREQS[idx],gAC().currentTime);
  // Actualizar filtro del ruido enmascarante si está activo
  if(maskNodes[ear]){
    maskNodes[ear].bpf.frequency.setValueAtTime(FREQS[idx],gAC().currentTime);
  }
}
function sFR(v){pF('right',+v);}
function sFL(v){pF('left',+v);}
function sDR(v){cD.right=+v;document.getElementById('dv-r').textContent=v+' dB HL';if(gains.right)gains.right.gain.setValueAtTime(d2g(+v,cF.right),gAC().currentTime);}
function sDL(v){cD.left=+v;document.getElementById('dv-l').textContent=v+' dB HL';if(gains.left)gains.left.gain.setValueAtTime(d2g(+v,cF.left),gAC().currentTime);}
function gAC(){if(!actx)actx=new(window.AudioContext||window.webkitAudioContext)();if(actx.state==='suspended')actx.resume();return actx;}
function d2g(db,freq){
  const iso=ISO[freq]||0,uc=cal[freq]||0,cd=db-iso+uc;
  return Math.pow(10,(Math.min(120,Math.max(-20,cd))-60)/20)*0.035;
}
function pTone(ear,freq,db){
  const ac=gAC();
  if(oscs[ear]){oscs[ear].frequency.setValueAtTime(freq,ac.currentTime);gains[ear].gain.setValueAtTime(d2g(db,freq),ac.currentTime);return;}
  const o=ac.createOscillator(),g=ac.createGain();
  o.type='sine';o.frequency.setValueAtTime(freq,ac.currentTime);
  g.gain.setValueAtTime(0,ac.currentTime);g.gain.linearRampToValueAtTime(d2g(db,freq),ac.currentTime+.05);
  o.connect(g);g.connect(ac.destination);o.start();
  oscs[ear]=o;gains[ear]=g;
  sWv(ear);
  document.getElementById('pb-'+ear[0]).classList.add('on');
  document.getElementById('ep-'+ear[0]).classList.add('glow-'+ear[0]);
}
function sT(ear){
  if(!oscs[ear])return;
  const ac=gAC();
  gains[ear].gain.linearRampToValueAtTime(0,ac.currentTime+.05);
  setTimeout(()=>{if(oscs[ear]){oscs[ear].stop();oscs[ear]=null;gains[ear]=null;}},110);
  stWv(ear);
  document.getElementById('pb-'+ear[0]).classList.remove('on');
  document.getElementById('ep-'+ear[0]).classList.remove('glow-r','glow-l');
}
function sE(ear){
  if(eOn[ear])return;
  eOn[ear]=true;pTone(ear,cF[ear],cD[ear]);
  document.getElementById('rb-'+ear[0]).classList.add('pulse-'+ear[0]);
  sCD(ear);
}
function sCD(ear){
  const id=ear[0],msec=(+document.getElementById('tsec').value||4)*1000;
  const ring=document.getElementById('ring-'+id),num=document.getElementById('cdn-'+id);
  document.getElementById('cd-'+id).classList.add('show');
  const t0=Date.now();
  function tick(){
    const rem=Math.max(0,msec-(Date.now()-t0));
    ring.style.strokeDashoffset=100*(1-rem/msec);num.textContent=Math.ceil(rem/1000);
    if(rem<=0){fE(ear,false);return;}
    cdR[ear]=requestAnimationFrame(tick);
  }
  cdR[ear]=requestAnimationFrame(tick);
}
function stCD(ear){
  if(cdR[ear]){cancelAnimationFrame(cdR[ear]);cdR[ear]=null;}
  const id=ear[0];document.getElementById('cd-'+id).classList.remove('show');
  document.getElementById('ring-'+id).style.strokeDashoffset=0;
}
function pR(ear){if(eOn[ear])fE(ear,true);}
function fE(ear,resp){
  if(!eOn[ear])return;
  eOn[ear]=false;stCD(ear);sT(ear);
  document.getElementById('rb-'+ear[0]).classList.remove('pulse-r','pulse-l');
  CD[ear][FIDX[cF[ear]]]={db:cD[ear],responded:resp,masked:maskOn[ear]};
  uTbl();dChart(ear);fpanel(ear,resp);
}
function cE(ear){if(!eOn[ear])return;eOn[ear]=false;stCD(ear);sT(ear);document.getElementById('rb-'+ear[0]).classList.remove('pulse-r','pulse-l');}
function sWv(ear){
  if(wA[ear])return;
  const c=document.getElementById('wc-'+ear[0]),col=ear==='right'?'#fb7185':'#38bdf8';
  function draw(){
    c.width=c.offsetWidth;const ctx=c.getContext('2d'),w=c.width,h=c.height;
    ctx.fillStyle='#f8fafc';ctx.fillRect(0,0,w,h);ctx.strokeStyle=col;ctx.lineWidth=2;ctx.shadowColor=col;ctx.shadowBlur=6;
    const amp=Math.max(4,Math.min(30,(cD[ear]+10)/130*30)),cyc=Math.max(2,Math.min(10,cF[ear]/250));
    ctx.beginPath();
    for(let x=0;x<w;x++){const y=h/2+Math.sin((x/w)*cyc*Math.PI*2+wP[ear])*amp;x?ctx.lineTo(x,y):ctx.moveTo(x,y);}
    ctx.stroke();wP[ear]+=0.11;wA[ear]=requestAnimationFrame(draw);
  }
  draw();
}
function stWv(ear){
  if(wA[ear]){cancelAnimationFrame(wA[ear]);wA[ear]=null;}
  const c=document.getElementById('wc-'+ear[0]);if(!c)return;
  const ctx=c.getContext('2d');ctx.clearRect(0,0,c.width,c.height);
  ctx.strokeStyle='#c5d4e3';ctx.lineWidth=1;ctx.beginPath();ctx.moveTo(0,c.height/2);ctx.lineTo(c.width,c.height/2);ctx.stroke();
}
function iCharts(){['right','left'].forEach(ear=>{dChart(ear);sChi(ear);});}
function sChi(ear){
  const id=ear[0],cv=document.getElementById('ch-'+id),tt=document.getElementById('tt-'+id);

  // ── helper: convierte coordenada de pantalla → coordenada interna del canvas ──
  function cvXY(clientX,clientY){
    const r=cv.getBoundingClientRect();
    return {
      mx:(clientX-r.left)*cv.width/r.width,
      my:(clientY-r.top)*cv.height/r.height
    };
  }

  // ── helper: ejecuta la selección de freq+dB y lanza el tono ──
  function doSelect(mx,my){
    const {freq,db}=gCC(mx,my);
    if(!freq||db===null)return;
    pF(ear,FREQS.indexOf(freq));
    if(ear==='right')sDR(db);else sDL(db);
    if(eOn[ear])cE(ear);
    sE(ear);
  }

  // ── MOUSE ──
  cv.addEventListener('mousemove',e=>{
    const {mx,my}=cvXY(e.clientX,e.clientY);
    const {freq,db}=gCC(mx,my);
    if(freq&&db!==null){
      const r=cv.getBoundingClientRect();
      tt.style.display='block';
      tt.style.left=(e.clientX-r.left+10)+'px';
      tt.style.top=(e.clientY-r.top-7)+'px';
      tt.textContent=freq+' Hz | '+db+' dB HL';
    } else tt.style.display='none';
  });
  cv.addEventListener('mouseleave',()=>{tt.style.display='none';});
  cv.addEventListener('mousedown',e=>{
    e.preventDefault();
    const {mx,my}=cvXY(e.clientX,e.clientY);
    doSelect(mx,my);
  });

  // ── TOUCH (móvil / tablet) ──
  cv.addEventListener('touchstart',e=>{
    e.preventDefault(); // evita scroll accidental
    const t=e.touches[0];
    const {mx,my}=cvXY(t.clientX,t.clientY);
    // mostrar tooltip brevemente
    const {freq,db}=gCC(mx,my);
    if(freq&&db!==null){
      const r=cv.getBoundingClientRect();
      tt.style.display='block';
      tt.style.left=(t.clientX-r.left+10)+'px';
      tt.style.top=(t.clientY-r.top-30)+'px'; // encima del dedo
      tt.textContent=freq+' Hz | '+db+' dB HL';
    }
  },{passive:false});
  cv.addEventListener('touchend',e=>{
    e.preventDefault();
    const t=e.changedTouches[0];
    const {mx,my}=cvXY(t.clientX,t.clientY);
    tt.style.display='none';
    doSelect(mx,my);
  },{passive:false});
  cv.addEventListener('touchmove',e=>{
    e.preventDefault(); // bloquea scroll mientras se usa el audiograma
    const t=e.touches[0];
    const {mx,my}=cvXY(t.clientX,t.clientY);
    const {freq,db}=gCC(mx,my);
    if(freq&&db!==null){
      const r=cv.getBoundingClientRect();
      tt.style.display='block';
      tt.style.left=(t.clientX-r.left+10)+'px';
      tt.style.top=(t.clientY-r.top-30)+'px';
      tt.textContent=freq+' Hz | '+db+' dB HL';
    } else tt.style.display='none';
  },{passive:false});
}
function gCC(mx,my){
  // Canvas interno: 600x340. LEFT=72,TOP=26,RIGHT=576,BOTTOM=296
  const LEFT=72,TOP=26,PW=504,PH=270,DB_MIN=-20,DB_SPAN=140;
  // FREQS_X tiene 9 columnas [0,250,...,8000]; las freq reales están en i=1..8
  const colI=Math.round((mx-LEFT)/PW*8)-1;
  const db=Math.round(((my-TOP)/PH*DB_SPAN+DB_MIN)/5)*5;
  if(colI>=0&&colI<8&&db>=-20&&db<=120)return{freq:FREQS[colI],db};
  return{freq:null,db:null};
}
function dChart(ear){
  // Y: -20 (arriba) → 120 dB (abajo) | X: 0, 250, 500, 1k, 2k, 3k, 4k, 6k, 8k
  const DB_MIN=-20,DB_MAX=120,DB_SPAN=140;
  const FREQS_X=[0,250,500,1000,2000,3000,4000,6000,8000];
  const col=ear==='right'?'#8b1a1a':'#1a3a6b';
  const colFill=ear==='right'?'rgba(204,0,24,.12)':'rgba(0,85,187,.12)';
  const id=ear[0],cv=document.getElementById('ch-'+id);
  // canvas más grande = símbolos más nítidos
  cv.width=600;cv.height=340;
  const ctx=cv.getContext('2d');
  const LEFT=72,TOP=26,RIGHT=576,BOTTOM=296,PH=BOTTOM-TOP,PW=RIGHT-LEFT;
  ctx.clearRect(0,0,600,340);
  // fondo con borde sutil
  ctx.fillStyle='#ffffff';ctx.fillRect(0,0,600,340);
  ctx.strokeStyle='rgba(180,200,220,.5)';ctx.lineWidth=1;
  ctx.strokeRect(LEFT,TOP,PW,PH);

  // Zona de pérdida auditiva leve (25-40 dB) — fondo amarillo muy suave
  const y25=TOP+((25-DB_MIN)/DB_SPAN)*PH;
  const y40=TOP+((40-DB_MIN)/DB_SPAN)*PH;
  ctx.fillStyle='rgba(255,240,180,.18)';ctx.fillRect(LEFT,y25,PW,y40-y25);
  // Zona moderada (40-70) — naranja muy suave
  const y70=TOP+((70-DB_MIN)/DB_SPAN)*PH;
  ctx.fillStyle='rgba(255,210,150,.12)';ctx.fillRect(LEFT,y40,PW,y70-y40);
  // Zona severa+ (70+) — rojo muy suave
  ctx.fillStyle='rgba(255,180,180,.10)';ctx.fillRect(LEFT,y70,PW,BOTTOM-y70);

  // Líneas horizontales cada 10 dB
  for(let db=DB_MIN;db<=DB_MAX;db+=10){
    const y=TOP+((db-DB_MIN)/DB_SPAN)*PH;
    ctx.strokeStyle=db===0?'rgba(10,144,96,.7)':db===25?'rgba(184,134,11,.45)':'rgba(180,200,218,.8)';
    ctx.lineWidth=db===0?2:db===25?1:.6;
    ctx.setLineDash(db===0||db===25?[]:[2,2]);
    ctx.beginPath();ctx.moveTo(LEFT,y);ctx.lineTo(RIGHT,y);ctx.stroke();
    ctx.setLineDash([]);
    ctx.fillStyle=db===0?'#0a9060':db===25?'#b88600':'#5a7490';
    ctx.font=`bold 10px JetBrains Mono,monospace`;
    ctx.textAlign='right';ctx.fillText(db,LEFT-6,y+4);
  }

  // Líneas verticales y etiquetas
  FREQS_X.forEach((f,i)=>{
    const x=LEFT+(i/(FREQS_X.length-1))*PW;
    ctx.strokeStyle='rgba(180,200,218,.8)';ctx.lineWidth=.6;ctx.setLineDash([2,2]);
    ctx.beginPath();ctx.moveTo(x,TOP);ctx.lineTo(x,BOTTOM);ctx.stroke();ctx.setLineDash([]);
    const lbl=f===0?'0':f>=1000?f/1000+'k':String(f);
    ctx.fillStyle='#3a5470';ctx.font='bold 10px JetBrains Mono,monospace';
    ctx.textAlign='center';ctx.fillText(lbl,x,BOTTOM+16);
  });

  // Etiquetas de ejes
  ctx.fillStyle='#3a5470';ctx.font='bold 9px JetBrains Mono,monospace';
  ctx.textAlign='center';
  ctx.save();ctx.translate(14,TOP+PH/2);ctx.rotate(-Math.PI/2);ctx.fillText('dB HL',0,0);ctx.restore();
  ctx.fillText('Frecuencia (Hz)',LEFT+PW/2,BOTTOM+32);

  // Título del oído
  const earLabel=ear==='right'?'OÍDO DERECHO (OD)':'OÍDO IZQUIERDO (OI)';
  ctx.fillStyle=col;ctx.font='bold 10px JetBrains Mono,monospace';
  ctx.textAlign='left';ctx.fillText(earLabel,LEFT,TOP-8);

  // Leyenda
  ctx.font='9px JetBrains Mono,monospace';ctx.fillStyle=col;
  ctx.textAlign='right';
  ctx.fillText(ear==='right'?'○ respondió   × estímulo':'× estímulo   ○ respondió',RIGHT,TOP-8);

  // Línea de conexión solo entre respuestas
  ctx.setLineDash([6,4]);ctx.strokeStyle=col+'77';ctx.lineWidth=2;
  let prev=null;
  CD[ear].forEach((d,i)=>{
    if(!d||!d.responded)return;
    const x=LEFT+((i+1)/(FREQS_X.length-1))*PW;
    const y=TOP+((d.db-DB_MIN)/DB_SPAN)*PH;
    if(prev){ctx.beginPath();ctx.moveTo(prev.x,prev.y);ctx.lineTo(x,y);ctx.stroke();}
    prev={x,y};
  });
  ctx.setLineDash([]);

  // Símbolos clínicos — más grandes y claros
  const R=9; // radio símbolo
  CD[ear].forEach((d,i)=>{
    if(!d)return;
    const x=LEFT+((i+1)/(FREQS_X.length-1))*PW;
    const y=TOP+((d.db-DB_MIN)/DB_SPAN)*PH;
    const masked=d.masked||false;

    // PASO 1 — círculo si respondió (dibujado primero, debajo)
    if(d.responded){
      ctx.beginPath();ctx.arc(x,y,R,0,2*Math.PI);
      ctx.fillStyle=masked?col:'#ffffff';ctx.fill();
      ctx.strokeStyle=col;ctx.lineWidth=3;ctx.stroke();
      // punto central para enmascarado
      if(masked){
        ctx.beginPath();ctx.arc(x,y,3,0,2*Math.PI);
        ctx.fillStyle='#ffffff';ctx.fill();
      }
    }

    // PASO 2 — × siempre encima con sombra para visibilidad
    ctx.shadowColor=ear==='right'?'rgba(0,60,150,.2)':'rgba(150,0,20,.2)';
    ctx.shadowBlur=3;
    ctx.strokeStyle=col;ctx.lineWidth=2.8;ctx.lineCap='round';
    ctx.beginPath();
    ctx.moveTo(x-R*.75,y-R*.75);ctx.lineTo(x+R*.75,y+R*.75);
    ctx.moveTo(x+R*.75,y-R*.75);ctx.lineTo(x-R*.75,y+R*.75);
    ctx.stroke();
    ctx.shadowBlur=0;ctx.lineCap='butt';
  });
  ctx.textAlign='left';
}
function rAll(){dChart('right');dChart('left');}
function uTbl(){
  ['right','left'].forEach(ear=>{
    const cells=document.getElementById('tr-'+ear[0]).querySelectorAll('td');
    CD[ear].forEach((d,i)=>{cells[i+1].textContent=d?d.db+(d.responded?' ○':' ×'):'—';cells[i+1].className=d?(d.responded?(ear==='right'?'vr':'vl'):''):'ve';});
  });
}
function clA(){
  ['right','left'].forEach(ear=>{if(maskOn[ear]){maskOn[ear]=false;stopMaskNoise(ear);const id=ear[0],btn=document.getElementById('mask-'+id);if(btn){btn.textContent=id==='r'?'⬜ ENMASCARAR OD':'⬜ ENMASCARAR OI';btn.style.fontWeight='';btn.style.background='transparent';}}});
  CD.right.fill(null);CD.left.fill(null);uTbl();rAll();
}
function dx(pta){
  if(pta===null)return{g:'Pendiente',c:'#5a85a8',p:'No evaluado',css:'dp'};
  if(pta<=25)return{g:'Normal',c:'#34d399',p:'Audición normal',css:'dn'};
  if(pta<=40)return{g:'Leve',c:'#fbbf24',p:'Hipoacusia leve',css:'dl'};
  if(pta<=55)return{g:'Moderada',c:'#fb923c',p:'Hipoacusia moderada',css:'dm'};
  if(pta<=70)return{g:'Moderada-Severa',c:'#fb923c',p:'Hipoacusia mod-severa',css:'ds'};
  if(pta<=90)return{g:'Severa',c:'#38bdf8',p:'Hipoacusia severa',css:'ds'};
  return{g:'Profunda',c:'#f43f5e',p:'Hipoacusia profunda',css:'ds'};
}
function cPTA(ear){
  const v=[1,2,3,5].map(i=>CD[ear][i]).filter(d=>d&&d.responded).map(d=>d.db);
  return v.length?Math.round(v.reduce((a,b)=>a+b,0)/v.length):null;
}
function gDG(dOD,dOI,pOD,pOI){
  if(pOD===null&&pOI===null)return'Sin datos suficientes';
  if(pOD===null)return'Hipoacusia unilateral izquierda ('+dOI.g+')';
  if(pOI===null)return'Hipoacusia unilateral derecha ('+dOD.g+')';
  if(pOD<=25&&pOI<=25)return'Audición normal bilateral';
  if(pOD>25&&pOI>25){const p=GRADES[Math.max(GRADES.indexOf(dOD.g),GRADES.indexOf(dOI.g))];return'Hipoacusia bilateral ('+p+')';}
  return'Hipoacusia asimétrica: OD '+dOD.g+' | OI '+dOI.g;
}
async function svS(){
  const name=document.getElementById('pname').value.trim();
  if(!name){fl('⚠ Ingresa el nombre del paciente','err');return;}
  const pOD=cPTA('right'),pOI=cPTA('left');
  const dOD=dx(pOD),dOI=dx(pOI),dg=gDG(dOD,dOI,pOD,pOI);
  const db=dbL();
  let p=db.patients.find(x=>x.name.toLowerCase()===name.toLowerCase());
  if(!p){
    p={id:nID(),name,age:document.getElementById('page').value||'',gender:document.getElementById('pgender').value,doc:'',phone:'',email:'',birthDate:'',medHistory:document.getElementById('pnotes').value||'',reason:'',createdAt:new Date().toISOString(),lastDiag:dOD.g+'/'+dOI.g};
  }else{p.lastDiag=dOD.g+'/'+dOI.g;}
  aPID=p.id;
  const s={id:nSID(),patientId:p.id,date:document.getElementById('pdate').value||new Date().toISOString().split('T')[0],doctor:document.getElementById('pdoc').value||'',institution:document.getElementById('pinst').value||'',notes:document.getElementById('pnotes').value||'',dataOD:JSON.parse(JSON.stringify(CD.right)),dataOI:JSON.parse(JSON.stringify(CD.left)),ptaOD:pOD,ptaOI:pOI,diagOD:dOD.g,diagOI:dOI.g,diagGlobal:dg,cal:JSON.parse(JSON.stringify(cal)),createdAt:new Date().toISOString()};
  document.getElementById('apn').textContent=p.name;
  document.getElementById('pid-b').innerHTML='<span style="font-family:var(--mono);font-size:10px;background:rgba(251,113,133,.1);color:var(--right);border:1px solid rgba(251,113,133,.25);padding:2px 8px;border-radius:20px;margin-left:9px;">'+p.id+'</span>';
  fl('⏳ Guardando...','ok');
  await apiSavePatient(p);
  await apiSaveSession(s);
  fl('✓ Sesión guardada — '+p.name);
}
function rPL(){
  const db=dbL(),q=document.getElementById('srch').value.toLowerCase(),fd=document.getElementById('fd').value,fs=document.getElementById('fs').value;
  let pts=[...db.patients];
  if(q)pts=pts.filter(p=>p.name.toLowerCase().includes(q)||p.id.toLowerCase().includes(q));
  if(fd)pts=pts.filter(p=>{const ld=p.lastDiag||'';return ld.includes(fd)||(fd==='Pendiente'&&!ld);});
  if(fs==='alpha')pts.sort((a,b)=>a.name.localeCompare(b.name));
  else if(fs==='sessions')pts.sort((a,b)=>db.sessions.filter(s=>s.patientId===b.id).length-db.sessions.filter(s=>s.patientId===a.id).length);
  else pts.sort((a,b)=>new Date(b.createdAt)-new Date(a.createdAt));
  const list=document.getElementById('plist');
  if(!pts.length){list.innerHTML='<div class="empty"><div class="ic">🔍</div><p>Sin resultados</p></div>';return;}
  list.innerHTML=pts.map(p=>{
    const ss=db.sessions.filter(s=>s.patientId===p.id),ls=ss[ss.length-1],ld=p.lastDiag||'';
    let css='dp';
    if(ld.includes('Normal'))css='dn';else if(ld.includes('Leve'))css='dl';else if(ld.includes('Moderada')||ld.includes('Severa')||ld.includes('Profunda'))css='ds';
    return'<div class="pc'+(aPID===p.id?' sel':'')+'" onclick="selP(\''+p.id+'\')">'+'<div class="pc-name">'+p.name+'</div>'+'<div class="pc-meta">'+p.id+' · '+(p.gender||'')+(p.age?' · '+p.age+' años':'')+'</div>'+'<div class="pc-diag '+css+'">'+(p.lastDiag||'Sin examen')+'</div>'+'<div style="font-family:var(--mono);font-size:10px;color:var(--dim);margin-top:8px;">📅 '+ss.length+' sesión(es)'+(ls?' · '+ls.date:'')+'</div></div>';
  }).join('');
}
function uSt(){
  const db=dbL(),today=new Date().toISOString().split('T')[0];
  document.getElementById('st-t').textContent=db.patients.length;
  document.getElementById('st-s').textContent=db.sessions.length;
  document.getElementById('st-d').textContent=db.sessions.filter(s=>s.date===today).length;
  document.getElementById('st-a').textContent=db.patients.filter(p=>{const ld=p.lastDiag||'';return ld.includes('Leve')||ld.includes('Moderada')||ld.includes('Severa')||ld.includes('Profunda');}).length;
}
function selP(id){aPID=id;rPL();rPD(id);rHist(id);}
function rPD(id){
  const db=dbL(),p=db.patients.find(x=>x.id===id);if(!p)return;
  const ss=db.sessions.filter(s=>s.patientId===id);
  if(currentRole==='recepcionista'){
    document.getElementById('pdp').innerHTML='<div class="card"><div style="display:flex;justify-content:space-between;align-items:start;margin-bottom:14px;flex-wrap:wrap;gap:7px;"><div><div style="font-size:19px;font-weight:700;">'+p.name+'</div><div style="font-family:var(--mono);font-size:10px;color:var(--dim);">'+p.id+' · '+(p.gender||'—')+' · '+(p.age||'—')+' años</div></div><div style="display:flex;gap:7px;"><button class="btn btn-x" onclick="delP(\''+id+'\')">🗑</button></div></div><div class="sep"></div><div style="font-family:var(--mono);font-size:11px;display:grid;grid-template-columns:1fr 1fr;gap:9px;margin-bottom:13px;"><div><span style="color:var(--dim);">Doc: </span>'+(p.doc||'—')+'</div><div><span style="color:var(--dim);">Tel: </span>'+(p.phone||'—')+'</div><div><span style="color:var(--dim);">Email: </span>'+(p.email||'—')+'</div><div><span style="color:var(--dim);">Sesiones: </span>'+ss.length+'</div></div><div style="background:rgba(251,191,36,.07);border:1px solid rgba(251,191,36,.2);border-radius:9px;padding:13px;font-family:var(--mono);font-size:11px;color:var(--orange);">⚠ Los resultados clínicos son confidenciales.<br>Solo el audiólogo puede verlos.</div></div>';
    return;
  }
  document.getElementById('pdp').innerHTML='<div class="card"><div style="display:flex;justify-content:space-between;align-items:start;margin-bottom:14px;flex-wrap:wrap;gap:7px;"><div><div style="font-size:19px;font-weight:700;">'+p.name+'</div><div style="font-family:var(--mono);font-size:10px;color:var(--dim);">'+p.id+' · '+(p.gender||'—')+' · '+(p.age||'—')+' años</div></div><div style="display:flex;gap:7px;flex-wrap:wrap;"><button class="btn btn-r" onclick="ldP(\''+id+'\')">📋 NUEVO EXAMEN</button><button class="btn btn-p" onclick="T(\'hist\')">📖 EXPEDIENTE</button><button class="btn btn-x" onclick="delP(\''+id+'\')">🗑</button></div></div><div class="sep"></div><div style="font-family:var(--mono);font-size:11px;display:grid;grid-template-columns:1fr 1fr;gap:9px;margin-bottom:13px;"><div><span style="color:var(--dim);">Doc: </span>'+(p.doc||'—')+'</div><div><span style="color:var(--dim);">Tel: </span>'+(p.phone||'—')+'</div></div>'+(p.medHistory?'<div style="font-family:var(--mono);font-size:11px;color:var(--dim);">Antecedentes: '+p.medHistory+'</div>':'')+'<div class="sep"></div><div class="stitle">Últimas sesiones</div>'+(!ss.length?'<p style="color:var(--dim);font-size:13px;">Sin sesiones</p>':[...ss].reverse().slice(0,3).map(s=>'<div class="si"><div class="si-d">📅 '+s.date+' — '+(s.doctor||'—')+'</div><div class="si-g">'+s.diagGlobal+'</div><div class="si-p">OD: '+(s.ptaOD!==null?s.ptaOD+' dB':'—')+' | OI: '+(s.ptaOI!==null?s.ptaOI+' dB':'—')+'</div></div>').join(''))+'</div>';
}
function rHist(id){
  const db=dbL(),p=db.patients.find(x=>x.id===id);
  const ss=db.sessions.filter(s=>s.patientId===id);if(!p)return;
  let html='<div style="display:flex;justify-content:space-between;align-items:center;margin-bottom:18px;flex-wrap:wrap;gap:10px;"><div><div style="font-size:22px;font-weight:700;">'+p.name+'</div><div style="font-family:var(--mono);font-size:10px;color:var(--dim);">'+p.id+' · '+ss.length+' sesión(es)</div></div><div style="display:flex;gap:8px;flex-wrap:wrap;"><button class="btn btn-g" onclick="pExp(\''+id+'\')">🖨️ IMPRIMIR</button><button class="btn btn-y" onclick="expP(\''+id+'\')">⬇ EXPORTAR</button></div></div>';
  html+='<div class="card" style="margin-bottom:14px;"><div class="stitle">Datos personales</div><div class="g3" style="font-family:var(--mono);font-size:11px;gap:10px;"><div><span style="color:var(--dim);">Género:</span> '+(p.gender||'—')+'</div><div><span style="color:var(--dim);">Edad:</span> '+(p.age||'—')+' años</div><div><span style="color:var(--dim);">Doc:</span> '+(p.doc||'—')+'</div><div><span style="color:var(--dim);">Tel:</span> '+(p.phone||'—')+'</div><div><span style="color:var(--dim);">Email:</span> '+(p.email||'—')+'</div><div><span style="color:var(--dim);">Reg:</span> '+(p.createdAt?p.createdAt.split('T')[0]:'—')+'</div></div>'+(p.medHistory?'<div class="sep"></div><div class="stitle">Antecedentes</div><div style="font-family:var(--mono);font-size:11px;color:var(--text2);">'+p.medHistory+'</div>':'')+'</div>';
  html+='<div class="stitle">Historial ('+ss.length+' sesiones)</div>';
  html+=!ss.length?'<div class="empty"><div class="ic">📅</div><p>Sin sesiones</p></div>':[...ss].reverse().map((s,idx)=>{
    const dOD=dx(s.ptaOD),dOI=dx(s.ptaOI);
    const tbl=(data,col)=>FREQS.map((f,i)=>{const d=data[i];return d?'<tr><td style="color:'+col+';">'+(f>=1000?f/1000+'k':f)+' Hz</td><td>'+d.db+' dB</td><td style="color:'+(d.responded?'#34d399':'#38bdf8')+'">'+(d.responded?'○':'×')+'</td></tr>':'';}).join('');
    return'<div class="card" style="margin-bottom:14px;border-color:'+(idx===0?'rgba(167,139,250,.4)':'var(--border2)')+'"><div style="display:flex;justify-content:space-between;flex-wrap:wrap;gap:8px;margin-bottom:12px;"><div><div style="font-family:var(--mono);font-size:10px;color:var(--purple);">SESIÓN '+(ss.length-idx)+' — '+s.date+'</div><div style="font-size:15px;font-weight:700;margin-top:4px;">'+s.diagGlobal+'</div></div><div style="font-family:var(--mono);font-size:10px;color:var(--dim);text-align:right;">'+(s.doctor?s.doctor+'<br>':'')+(s.institution||'')+'</div></div><div class="g2" style="margin-bottom:12px;"><div style="background:var(--bg);border-radius:8px;padding:12px;border:1px solid rgba(251,113,133,.2);"><div style="font-family:var(--mono);font-size:10px;color:var(--right);margin-bottom:5px;">OD — '+s.diagOD+'</div><div style="font-size:22px;color:'+dOD.c+';font-weight:700;">'+(s.ptaOD!==null?s.ptaOD+' dB':'—')+'</div><table style="width:100%;margin-top:8px;border-collapse:collapse;font-family:var(--mono);font-size:10px;">'+tbl(s.dataOD,'#fb7185')+'</table></div><div style="background:var(--bg);border-radius:8px;padding:12px;border:1px solid rgba(56,189,248,.2);"><div style="font-family:var(--mono);font-size:10px;color:var(--left);margin-bottom:5px;">OI — '+s.diagOI+'</div><div style="font-size:22px;color:'+dOI.c+';font-weight:700;">'+(s.ptaOI!==null?s.ptaOI+' dB':'—')+'</div><table style="width:100%;margin-top:8px;border-collapse:collapse;font-family:var(--mono);font-size:10px;">'+tbl(s.dataOI,'#38bdf8')+'</table></div></div><div style="display:flex;gap:8px;flex-wrap:wrap;"><button class="btn btn-p" onclick="gIS(\''+s.id+'\')">📋 INFORME</button><button class="btn btn-x" onclick="delS(\''+s.id+'\',\''+id+'\')">🗑 BORRAR</button></div></div>';
  }).join('');
  document.getElementById('hcont').innerHTML=html;
}
function ldP(id){
  const db=dbL(),p=db.patients.find(x=>x.id===id);if(!p)return;
  aPID=id;document.getElementById('pname').value=p.name;document.getElementById('page').value=p.age||'';
  document.getElementById('pgender').value=p.gender||'Masculino';document.getElementById('pnotes').value=p.medHistory||'';
  document.getElementById('pdate').value=new Date().toISOString().split('T')[0];
  document.getElementById('apn').textContent=p.name;clA();T('exam');fl('Paciente cargado: '+p.name);
}
function gI(){
  const pOD=cPTA('right'),pOI=cPTA('left');
  if(pOD===null&&pOI===null){fl('⚠ Realiza primero las pruebas','err');return;}
  const dOD=dx(pOD),dOI=dx(pOI);
  const s={date:document.getElementById('pdate').value,doctor:document.getElementById('pdoc').value,institution:document.getElementById('pinst').value,notes:document.getElementById('pnotes').value,dataOD:CD.right,dataOI:CD.left,ptaOD:pOD,ptaOI:pOI,diagOD:dOD.g,diagOI:dOI.g,diagGlobal:gDG(dOD,dOI,pOD,pOI)};
  const p={name:document.getElementById('pname').value||'Sin nombre',age:document.getElementById('page').value,gender:document.getElementById('pgender').value};
  rIH(p,s,dOD,dOI);
}
function gIS(sid){
  const db=dbL(),s=db.sessions.find(x=>x.id===sid);if(!s)return;
  const p=db.patients.find(x=>x.id===s.patientId);
  T('exam'); // el rbox está en la pestaña exam
  setTimeout(()=>{ rIH(p,s,dx(s.ptaOD),dx(s.ptaOI)); },80);
}
function rIH(p,s,dOD,dOI){
  const recs=[];
  if(s.ptaOD!==null&&s.ptaOD>40)recs.push('Oído derecho: Se detectó pérdida auditiva moderada-severa. Se recomienda evaluación con otólogo y valoración de auxiliar auditivo.');
  else if(s.ptaOD!==null&&s.ptaOD>25)recs.push('Oído derecho: Pérdida auditiva leve detectada. Se sugiere seguimiento audiológico en 6 meses.');
  if(s.ptaOI!==null&&s.ptaOI>40)recs.push('Oído izquierdo: Se detectó pérdida auditiva moderada-severa. Se recomienda evaluación con otólogo y valoración de auxiliar auditivo.');
  else if(s.ptaOI!==null&&s.ptaOI>25)recs.push('Oído izquierdo: Pérdida auditiva leve detectada. Se sugiere seguimiento audiológico en 6 meses.');
  if(!recs.length)recs.push('Audición bilateral dentro de límites normales. Se recomienda control audiológico en 2 años.');
  recs.push('Evitar exposición prolongada a ruidos superiores a 85 dB sin protección auditiva.');
  const audCode='AUD-'+Math.floor(Math.random()*9999).toString().padStart(4,'0');
  const tbRows=(data,tagBg)=>FREQS.map((f,i)=>{
    const d=data[i];if(!d)return'';
    const resp=d.responded;
    const fLabel=(f>=1000?f/1000+'k':f)+' Hz';
    const dbColor=d.db<=25?'#16a34a':d.db<=40?'#d97706':d.db<=55?'#ea580c':'#dc2626';
    return '<tr style="border-bottom:1px solid #f1f5f9;">'
      +'<td style="padding:9px 14px;color:#374151;font-weight:600;font-size:13px;">'+fLabel+'</td>'
      +'<td style="padding:9px 14px;text-align:center;"><span style="background:'+dbColor+'18;color:'+dbColor+';padding:3px 12px;border-radius:20px;font-weight:700;font-size:13px;border:1px solid '+dbColor+'30;">'+d.db+' dB</span></td>'
      +'<td style="padding:9px 14px;text-align:center;"><span style="display:inline-flex;align-items:center;justify-content:center;width:26px;height:26px;border-radius:50%;'+(resp?'background:#dcfce7;color:#16a34a;border:1.5px solid #86efac;':'background:#fee2e2;color:#dc2626;border:1.5px solid #fca5a5;')+'font-size:13px;font-weight:800;">'+(resp?'✓':'✗')+'</span></td></tr>';
  }).join('');
  const earCard=(earLabel,tagBg,lightBg,borderCol,dInfo,pta,data)=>
    '<div style="background:'+lightBg+';border-radius:16px;border:1.5px solid '+borderCol+';overflow:hidden;box-shadow:0 4px 24px rgba(0,0,0,0.09);">'
    +'<div style="background:'+tagBg+';padding:14px 20px;display:flex;justify-content:space-between;align-items:center;">'
    +'<div style="display:flex;align-items:center;gap:10px;"><div style="width:10px;height:10px;border-radius:50%;background:rgba(255,255,255,0.85);"></div><span style="color:#fff;font-weight:800;font-size:15px;letter-spacing:1.5px;">OÍDO '+earLabel+'</span></div>'
    +'<span style="background:rgba(255,255,255,0.2);color:#fff;padding:4px 14px;border-radius:20px;font-size:11px;font-weight:700;letter-spacing:0.5px;border:1px solid rgba(255,255,255,0.3);">'+dInfo.g.toUpperCase()+'</span></div>'
    +'<div style="padding:20px 22px;">'
    +'<div style="display:flex;align-items:baseline;gap:6px;margin-bottom:6px;">'
    +'<span style="font-size:52px;font-weight:900;color:'+tagBg+';line-height:1;">'+(pta!==null?pta:'—')+'</span>'
    +(pta!==null?'<span style="font-size:18px;font-weight:600;color:'+tagBg+'99;">dB HL</span>':'')+'</div>'
    +'<div style="font-size:13px;color:#64748b;margin-bottom:18px;font-style:italic;">'+dInfo.p+'</div>'
    +'<div style="border-radius:10px;overflow:hidden;border:1px solid '+borderCol+';">'
    +'<table style="width:100%;border-collapse:collapse;font-size:13px;">'
    +'<thead><tr style="background:'+tagBg+'12;">'
    +'<th style="padding:9px 14px;text-align:left;font-size:10px;color:#94a3b8;letter-spacing:2px;font-weight:700;border-bottom:1px solid '+borderCol+';">FRECUENCIA</th>'
    +'<th style="padding:9px 14px;text-align:center;font-size:10px;color:#94a3b8;letter-spacing:2px;font-weight:700;border-bottom:1px solid '+borderCol+';">UMBRAL</th>'
    +'<th style="padding:9px 14px;text-align:center;font-size:10px;color:#94a3b8;letter-spacing:2px;font-weight:700;border-bottom:1px solid '+borderCol+';">RESP.</th>'
    +'</tr></thead><tbody>'+tbRows(data,tagBg)+'</tbody></table></div></div></div>';
  const box=document.getElementById('rbox');
  box.innerHTML=
  '<div id="report-content" style="font-family:\'DM Sans\',sans-serif;background:#ffffff;border-radius:18px;overflow:hidden;box-shadow:0 8px 48px rgba(0,0,0,0.16);">'

  /* HEADER */
  +'<div style="background:linear-gradient(135deg,#0d2137 0%,#12304f 55%,#0c4272 100%);padding:28px 32px;position:relative;overflow:hidden;">'
  +'<div style="position:absolute;top:-50px;right:-50px;width:200px;height:200px;border-radius:50%;background:rgba(251,113,133,0.08);"></div>'
  +'<div style="position:absolute;bottom:-40px;left:30%;width:150px;height:150px;border-radius:50%;background:rgba(251,113,133,0.05);"></div>'
  +'<div style="display:flex;justify-content:space-between;align-items:flex-start;flex-wrap:wrap;gap:16px;position:relative;">'
  +'<div>'
  +'<div style="font-family:\'JetBrains Mono\',monospace;font-size:30px;font-weight:700;color:#fff;letter-spacing:3px;margin-bottom:5px;">AUDIO<span style="color:#fb7185;">SCOPE</span></div>'
  +'<div style="font-size:11px;color:#7fb0cc;letter-spacing:2.5px;text-transform:uppercase;">UMNG · Ing. BMD · Procesamiento de Señales</div></div>'
  +'<div style="text-align:right;">'
  +'<div style="font-size:10px;color:#7fb0cc;letter-spacing:2px;margin-bottom:8px;text-transform:uppercase;">Informe Audiológico</div>'
  +'<div style="background:rgba(251,113,133,0.12);border:1px solid rgba(251,113,133,0.3);padding:10px 18px;border-radius:12px;">'
  +'<div style="font-size:20px;font-weight:700;color:#fb7185;">'+s.date+'</div>'
  +'<div style="font-size:10px;color:#7fb0cc;margin-top:3px;letter-spacing:1px;">Ref: '+audCode+'</div></div></div></div></div>'

  /* DATOS PACIENTE */
  +'<div style="padding:22px 32px;background:#f8fafc;border-bottom:2px solid #e2e8f0;">'
  +'<div style="font-size:10px;color:#94a3b8;letter-spacing:2px;font-weight:600;margin-bottom:12px;text-transform:uppercase;">Datos del Paciente</div>'
  +'<div style="border:1.5px solid #e2e8f0;border-radius:12px;overflow:hidden;background:#fff;">'
  +'<div style="display:grid;grid-template-columns:repeat(3,1fr);">'
  +'<div style="padding:14px 20px;border-right:1px solid #f1f5f9;border-bottom:1px solid #f1f5f9;">'
  +'<div style="font-size:10px;color:#94a3b8;letter-spacing:1.5px;font-weight:600;margin-bottom:5px;">PACIENTE</div>'
  +'<div style="font-size:16px;font-weight:800;color:#0f2744;">'+p.name+'</div></div>'
  +'<div style="padding:14px 20px;border-right:1px solid #f1f5f9;border-bottom:1px solid #f1f5f9;">'
  +'<div style="font-size:10px;color:#94a3b8;letter-spacing:1.5px;font-weight:600;margin-bottom:5px;">EDAD / GÉNERO</div>'
  +'<div style="font-size:15px;font-weight:700;color:#1e293b;">'+(p.age||'—')+' años · '+(p.gender||'—')+'</div></div>'
  +'<div style="padding:14px 20px;border-bottom:1px solid #f1f5f9;">'
  +'<div style="font-size:10px;color:#94a3b8;letter-spacing:1.5px;font-weight:600;margin-bottom:5px;">DOCUMENTO</div>'
  +'<div style="font-size:15px;font-weight:700;color:#1e293b;">'+(p.doc||'—')+'</div></div>'
  +'<div style="padding:14px 20px;border-right:1px solid #f1f5f9;">'
  +'<div style="font-size:10px;color:#94a3b8;letter-spacing:1.5px;font-weight:600;margin-bottom:5px;">MÉDICO TRATANTE</div>'
  +'<div style="font-size:15px;font-weight:700;color:#1e293b;">'+(s.doctor||'—')+'</div></div>'
  +'<div style="padding:14px 20px;border-right:1px solid #f1f5f9;">'
  +'<div style="font-size:10px;color:#94a3b8;letter-spacing:1.5px;font-weight:600;margin-bottom:5px;">INSTITUCIÓN</div>'
  +'<div style="font-size:15px;font-weight:700;color:#1e293b;">'+(s.institution||'—')+'</div></div>'
  +'<div style="padding:14px 20px;">'
  +'<div style="font-size:10px;color:#94a3b8;letter-spacing:1.5px;font-weight:600;margin-bottom:5px;">FECHA</div>'
  +'<div style="font-size:15px;font-weight:700;color:#1e293b;">'+s.date+'</div></div>'
  +'</div></div></div>'

  /* DIAGNÓSTICO */
  +'<div style="padding:20px 32px;background:#fff;border-bottom:1px solid #e2e8f0;">'
  +'<div style="font-size:10px;color:#94a3b8;letter-spacing:2px;font-weight:600;margin-bottom:12px;text-transform:uppercase;">Diagnóstico</div>'
  +'<div style="display:flex;align-items:center;gap:16px;background:linear-gradient(135deg,#eff6ff,#f0fdf9);border:1.5px solid #bfdbfe;border-radius:14px;padding:18px 22px;">'
  +'<div style="min-width:50px;height:50px;border-radius:12px;background:linear-gradient(135deg,#2563eb,#1d4ed8);display:flex;align-items:center;justify-content:center;font-size:24px;box-shadow:0 4px 12px rgba(37,99,235,0.3);">🩺</div>'
  +'<div>'
  +'<div style="font-size:11px;color:#64748b;letter-spacing:1.5px;font-weight:600;margin-bottom:5px;text-transform:uppercase;">Resultado Global</div>'
  +'<div style="font-size:22px;font-weight:800;color:#1e40af;">'+s.diagGlobal+'</div></div></div></div>'

  /* RESULTADOS OÍDOS */
  +'<div style="padding:20px 32px;background:#f8fafc;border-bottom:1px solid #e2e8f0;">'
  +'<div style="font-size:10px;color:#94a3b8;letter-spacing:2px;font-weight:600;margin-bottom:14px;text-transform:uppercase;">Resultados por Oído</div>'
  +'<div style="display:grid;grid-template-columns:1fr 1fr;gap:16px;">'
  +earCard('DERECHO','#0ea5e9','#f0f9ff','#bae6fd',dOD,s.ptaOD,s.dataOD)
  +earCard('IZQUIERDO','#f43f5e','#fff1f2','#fecdd3',dOI,s.ptaOI,s.dataOI)
  +'</div></div>'

  /* RECOMENDACIONES */
  +'<div style="padding:20px 32px;background:#fff;border-bottom:1px solid #e2e8f0;">'
  +'<div style="font-size:10px;color:#94a3b8;letter-spacing:2px;font-weight:600;margin-bottom:14px;text-transform:uppercase;">Recomendaciones Clínicas</div>'
  +'<div style="display:flex;flex-direction:column;gap:10px;">'
  +recs.map((r,i)=>'<div style="display:flex;gap:14px;align-items:flex-start;padding:13px 18px;background:'+(i===0?'#f0fdf4':'#f8fafc')+';border-radius:10px;border-left:4px solid '+(i===0?'#22c55e':'#cbd5e1')+';">'
    +'<span style="font-size:16px;flex-shrink:0;margin-top:1px;">'+(i===0&&recs.length===2?'⚠️':i===0?'✅':'📌')+'</span>'
    +'<span style="font-size:13px;color:#374151;line-height:1.6;">'+r+'</span></div>').join('')
  +'</div></div>'

  /* FOOTER */
  +'<div style="padding:22px 32px;background:#f8fafc;display:flex;justify-content:space-between;align-items:flex-end;flex-wrap:wrap;gap:16px;">'
  +'<div>'
  +'<div style="font-size:10px;color:#94a3b8;letter-spacing:1px;margin-bottom:8px;text-transform:uppercase;">Firma y Sello del Profesional</div>'
  +'<div style="border-bottom:2px solid #94a3b8;width:240px;height:40px;"></div>'
  +'<div style="font-size:12px;color:#64748b;margin-top:6px;">'+(s.doctor||'Audiólogo responsable')+'</div></div>'
  +'<div style="text-align:right;">'
  +'<div style="font-size:10px;color:#94a3b8;letter-spacing:1px;margin-bottom:4px;text-transform:uppercase;">Código de Informe</div>'
  +'<div style="font-size:16px;font-weight:700;color:#1e40af;font-family:monospace;letter-spacing:2px;">'+audCode+'</div>'
  +'<div style="font-size:10px;color:#cbd5e1;margin-top:6px;">AudioScope Pro v3 · ESP32</div></div></div>'

  +'</div>'
  +'<div style="display:flex;gap:9px;margin-top:16px;flex-wrap:wrap;">'
  +'<button class="btn btn-g" onclick="pImp()">🖨️ IMPRIMIR / GUARDAR PDF</button>'
  +'<button class="btn btn-x" onclick="document.getElementById(\'rbox\').classList.remove(\'show\')">✕ CERRAR</button></div>'
  +'<p style="font-family:monospace;font-size:10px;color:#64748b;margin-top:8px;">💡 En el diálogo de impresión elige <strong>Guardar como PDF</strong> para descargarlo.</p>';
  box.classList.add('show');box.scrollIntoView({behavior:'smooth'});
}
// ── Impresión / PDF offline con window.print() ──
// No requiere internet ni librerías externas. El navegador genera el PDF.
function _getPrintStyles(){
  return'<style>'
  +'@import url(\'https://fonts.googleapis.com/css2?family=JetBrains+Mono:wght@400;700&family=DM+Sans:wght@400;600;700;900&display=swap\');'
  +'*{margin:0;padding:0;box-sizing:border-box;-webkit-print-color-adjust:exact;print-color-adjust:exact;}'
  +'body{font-family:\'DM Sans\',sans-serif;background:#fff;color:#1e2d1a;font-size:13px;}'
  +'@page{size:A4 portrait;margin:14mm 12mm;}'
  +'@media print{'
  +'  body{margin:0;}'
  +'  .no-print{display:none!important;}'
  +'  .page-break{page-break-before:always;}'
  +'}'
  +'</style>';
}

function pImp(){
  // Imprimir solo el informe de la sesión actual (el rbox)
  const rc=document.getElementById('report-content');
  if(!rc){fl('⚠ Genera el informe primero','err');return;}
  fl('✓ Abriendo diálogo de impresión...');
  const w=window.open('','_blank','width=900,height=700');
  w.document.write('<!DOCTYPE html><html lang="es"><head><meta charset="UTF-8"><title>Informe AudioScope</title>'
    +_getBaseStyles()
    +'</head><body style="padding:20px;background:#fff;">'+rc.outerHTML+'</body></html>');
  w.document.close();
  w.onload=function(){w.focus();setTimeout(()=>{w.print();},200);};
}

function _getBaseStyles(){
  // Estilos mínimos para que el informe se vea bien al imprimir
  return '<style>'
  +'*{box-sizing:border-box;-webkit-print-color-adjust:exact;print-color-adjust:exact;}'
  +'body{font-family:\'DM Sans\',Arial,sans-serif;font-size:13px;color:#1e293b;background:#fff;}'
  +'@page{size:A4 portrait;margin:12mm;}'
  +'table{border-collapse:collapse;width:100%;}'
  +'td,th{padding:7px 12px;}'
  +'div{box-sizing:border-box;}'
  +'</style>';
}

function _printContent(bodyHtml, title){
  // Para expediente completo: abrir ventana nueva y hacer print
  fl('✓ Abriendo diálogo de impresión...');
  const w=window.open('','_blank','width=950,height=750');
  w.document.write('<!DOCTYPE html><html lang="es"><head><meta charset="UTF-8"><title>'+title+'</title>'
    +'<style>'
    +'*{box-sizing:border-box;-webkit-print-color-adjust:exact;print-color-adjust:exact;}'
    +'body{font-family:\'DM Sans\',Arial,sans-serif;font-size:12px;color:#1e293b;background:#fff;padding:24px;}'
    +'@page{size:A4 portrait;margin:12mm;}'
    +'.card{background:#f8fafc;border:1px solid #e2e8f0;border-radius:10px;padding:16px;margin-bottom:14px;}'
    +'.stitle{font-size:9px;letter-spacing:2px;color:#2d5a27;text-transform:uppercase;font-weight:700;margin-bottom:10px;}'
    +'.g2{display:grid;grid-template-columns:1fr 1fr;gap:14px;}'
    +'.g3{display:grid;grid-template-columns:1fr 1fr 1fr;gap:10px;}'
    +'.sep{border-top:1px solid #e2e8f0;margin:12px 0;}'
    +'.si{background:#f1f5f9;border-radius:8px;padding:10px 13px;margin-bottom:8px;}'
    +'.si-d{font-size:10px;color:#64748b;margin-bottom:3px;font-family:monospace;}'
    +'.si-g{font-weight:700;font-size:13px;color:#1e293b;margin-bottom:2px;}'
    +'.si-p{font-size:11px;color:#475569;}'
    +'table{border-collapse:collapse;width:100%;font-size:11px;}'
    +'td,th{padding:6px 10px;border-bottom:1px solid #f1f5f9;}'
    +'.btn{display:none;}'  // ocultar botones al imprimir
    +'</style>'
    +'</head><body>'+bodyHtml+'</body></html>');
  w.document.close();
  w.onload=function(){w.focus();setTimeout(()=>{w.print();},200);};
}

function pExp(id){
  const db=dbL(),p=db.patients.find(x=>x.id===id);if(!p)return;
  const hcont=document.getElementById('hcont');if(!hcont)return;
  _printContent(
    '<div style="padding:24px;">'
    +'<h2 style="color:#8b1a1a;font-family:monospace;font-size:20px;margin-bottom:4px;">'+p.name+'</h2>'
    +'<div style="font-size:10px;color:#64748b;letter-spacing:2px;font-family:monospace;margin-bottom:18px;">EXPEDIENTE AUDIOLÓGICO · AudioScope Pro v3</div>'
    +'<hr style="border:none;border-top:2px solid #c8a84b;margin-bottom:18px;">'
    +hcont.innerHTML
    +'</div>',
    'Expediente_'+p.name.replace(/\s+/g,'_')+'_AudioScope'
  );
}
function aVP(html){
  _printContent('<div style="padding:24px;">'+html+'</div>','Expediente_AudioScope');
}
function bCG(){
  const g=document.getElementById('cgrid');g.innerHTML='';
  FREQS.forEach(f=>{
    const cell=document.createElement('div');cell.className='cal-cell';
    cell.innerHTML='<div class="cal-freq">'+(f>=1000?f/1000+'k':f)+' Hz</div><input class="cal-inp" type="number" id="cc-'+f+'" value="'+(cal[f]||0)+'" step="0.5" onchange="cal['+f+']=parseFloat(this.value)||0;uCB('+f+');uCS();"><div class="cal-bar"><div class="cal-fill" id="cb-'+f+'" style="width:50%;"></div></div><div style="font-family:var(--mono);font-size:9px;color:var(--dim);margin-top:5px;" id="ct-'+f+'">±0 dB</div>';
    g.appendChild(cell);uCB(f);
  });
}
function uCB(f){
  const v=cal[f]||0,pct=Math.min(100,Math.max(0,(v+20)/40*100));
  const fi=document.getElementById('cb-'+f),ti=document.getElementById('ct-'+f);
  if(fi){fi.style.width=pct+'%';fi.style.background=v>0?'var(--green)':v<0?'var(--left)':'var(--yellow)';}
  if(ti)ti.textContent=(v>0?'+':'')+v.toFixed(1)+' dB';
}
function uCS(){
  let h='';
  FREQS.forEach(f=>{const v=cal[f]||0,iso=ISO[f];h+='<span style="color:var(--text2);">'+(f>=1000?f/1000+'k':f)+'Hz</span>: <span style="color:'+(v>0?'var(--green)':v<0?'var(--left)':'var(--dim)')+';">'+(v>0?'+':'')+v+'dB</span> + <span style="color:var(--orange);">'+(iso>0?'+':'')+iso+'ISO</span> = <span style="color:var(--right);">'+(v>0?'+':'')+(v+iso).toFixed(1)+'dB</span> &nbsp;&nbsp;';});
  document.getElementById('csum').innerHTML=h;
  const total=Object.values(cal).reduce((a,b)=>a+Math.abs(b),0);
  const cb=document.getElementById('calb');cb.textContent=total===0?'CAL:DEFAULT':'CAL:ACTIVA✓';cb.style.color=total===0?'var(--dim)':'var(--green)';
}
function tCT(){if(calOn)stCT();else staCT();}
function staCT(){
  const ac=gAC(),freq=+document.getElementById('cfs').value,db=+document.getElementById('crd').value;
  if(calOsc){calOsc.stop();calOsc=null;}
  calOsc=ac.createOscillator();calGn=ac.createGain();
  calOsc.type='sine';calOsc.frequency.setValueAtTime(freq,ac.currentTime);
  calGn.gain.setValueAtTime(d2g(db,freq),ac.currentTime);
  calOsc.connect(calGn);calGn.connect(ac.destination);calOsc.start();
  calOn=true;document.getElementById('cpb').textContent='⏹ DETENER';
  document.getElementById('cst').className='cal-st play';document.getElementById('cst-t').textContent='Emitiendo '+freq+' Hz a '+db+' dB HL';
}
function stCT(){
  if(calOsc){const ac=gAC();calGn.gain.linearRampToValueAtTime(0,ac.currentTime+.05);setTimeout(()=>{if(calOsc){calOsc.stop();calOsc=null;}},110);}
  calOn=false;document.getElementById('cpb').textContent='▶ EMITIR TONO PRUEBA';
  document.getElementById('cst').className='cal-st idle';document.getElementById('cst-t').textContent='Sin tono activo.';
}
function uCT(){if(calOn){stCT();setTimeout(staCT,150);}}
function rCal(){if(!confirm('¿Restaurar correcciones a 0?'))return;FREQS.forEach(f=>{cal[f]=0;const i=document.getElementById('cc-'+f);if(i)i.value=0;uCB(f);});uCS();fl('Calibración restaurada');}
function sCal(){localStorage.setItem('asc_cal',JSON.stringify(cal));uCS();fl('✓ Calibración guardada');}
function sNP(){document.getElementById('modal-p').classList.add('show');}
function cM(id){document.getElementById(id).classList.remove('show');}
async function crP(){
  const name=document.getElementById('mn').value.trim();if(!name){fl('⚠ Nombre obligatorio','err');return;}
  const p={id:nID(),name,gender:document.getElementById('mg').value,birthDate:document.getElementById('mb').value,doc:document.getElementById('md').value,phone:document.getElementById('mph').value,email:document.getElementById('me').value,medHistory:document.getElementById('mh').value,reason:document.getElementById('mrc').value,createdAt:new Date().toISOString(),lastDiag:''};
  if(p.birthDate){const d=new Date(p.birthDate);p.age=Math.floor((Date.now()-d)/(365.25*24*3600*1000));}
  cM('modal-p');fl('⏳ Guardando...','ok');
  await apiSavePatient(p);
  selP(p.id);fl('✓ Paciente creado: '+p.name);
  ['mn','mb','md','mph','me','mh','mrc'].forEach(id=>{document.getElementById(id).value='';});
}
async function delP(id){
  if(!confirm('¿Eliminar paciente y TODAS sus sesiones?'))return;
  if(aPID===id)aPID=null;
  document.getElementById('pdp').innerHTML='<div class="empty"><div class="ic">👤</div><p>Selecciona un paciente</p></div>';
  await apiDeletePatient(id);
  fl('Paciente eliminado');
}
async function delS(sid,pid){
  if(!confirm('¿Eliminar esta sesión?'))return;
  await apiDeleteSession(sid);
  rHist(pid);rPD(pid);fl('Sesión eliminada');
}
function expAll(){
  const db=dbL(),b=new Blob([JSON.stringify(db,null,2)],{type:'application/json'}),a=document.createElement('a');
  a.href=URL.createObjectURL(b);a.download='audioscope_'+new Date().toISOString().split('T')[0]+'.json';a.click();fl('✓ Exportado');
}
function expP(id){
  const db=dbL(),p=db.patients.find(x=>x.id===id),ss=db.sessions.filter(s=>s.patientId===id);
  const b=new Blob([JSON.stringify({patient:p,sessions:ss},null,2)],{type:'application/json'}),a=document.createElement('a');
  a.href=URL.createObjectURL(b);a.download='paciente_'+p.name.replace(/\s/g,'_')+'.json';a.click();
}
async function impJSON(ev){
  const f=ev.target.files[0];if(!f)return;
  const r=new FileReader();
  r.onload=async e=>{
    try{
      const imp=JSON.parse(e.target.result);
      let added=0;
      const db=dbL();
      if(imp.patients&&imp.sessions){
        for(const p of imp.patients){if(!db.patients.find(x=>x.id===p.id)){await apiSavePatient(p);added++;}}
        for(const s of imp.sessions){if(!db.sessions.find(x=>x.id===s.id))await apiSaveSession(s);}
      } else if(imp.patient&&imp.sessions){
        if(!db.patients.find(x=>x.id===imp.patient.id)){await apiSavePatient(imp.patient);added++;}
        for(const s of imp.sessions){if(!db.sessions.find(x=>x.id===s.id))await apiSaveSession(s);}
      }
      fl('✓ Importado: '+added+' paciente(s)');
    }catch(err){fl('⚠ Error al importar','err');}
  };
  r.readAsText(f);ev.target.value='';
}
function fl(msg,type='ok'){
  const el=document.createElement('div');el.className='fm'+(type==='err'?' err':'');el.textContent=msg;
  document.body.appendChild(el);setTimeout(()=>{el.style.animation='fo .5s forwards';setTimeout(()=>el.remove(),500);},2500);
}
function fpanel(ear,ok){
  const p=document.getElementById('ep-'+ear[0]);
  const d=document.createElement('div');
  d.style.cssText='position:absolute;bottom:9px;right:9px;font-family:var(--mono);font-size:10px;color:'+(ok?'var(--green)':'var(--left)')+';background:var(--bg);border:1px solid;padding:4px 10px;border-radius:20px;animation:fo 2s forwards;';
  d.textContent=ok?'✓ RESPONDE':'✕ SIN RESPUESTA';p.appendChild(d);setTimeout(()=>d.remove(),2000);
}
document.addEventListener('keydown',e=>{
  if(e.code==='Space'&&e.shiftKey){e.preventDefault();sE('right');}
  if(e.code==='Enter'&&e.shiftKey){e.preventDefault();sE('left');}
  if(e.code==='Space'&&!e.shiftKey&&eOn.right){e.preventDefault();pR('right');}
  if(e.code==='Enter'&&!e.shiftKey&&eOn.left){e.preventDefault();pR('left');}
});
document.addEventListener('keyup',e=>{
  if(e.code==='Space'&&!eOn.right)sT('right');
  if(e.code==='Enter'&&!eOn.left)sT('left');
});
</script></body></html>
)rawliteral";

// ─────────────────────────────────────────────────
void onWsEvent(AsyncWebSocket* server, AsyncWebSocketClient* client,
               AwsEventType type, void* arg, uint8_t* data, size_t len) {
  switch(type){
    case WS_EVT_CONNECT:
      Serial.printf("[WS] #%u conectado\n", client->id());
      client->text("{\"type\":\"welcome\"}");
      break;
    case WS_EVT_DISCONNECT:
      Serial.printf("[WS] #%u desconectado\n", client->id());
      break;
    case WS_EVT_DATA:{
      String msg="";
      for(size_t i=0;i<len;i++) msg+=(char)data[i];
      break;
    }
    default: break;
  }
}

void sendButtonEvent(const char* ear, const char* eventType){
  char json[64];
  snprintf(json, sizeof(json), "{\"type\":\"%s\",\"ear\":\"%s\"}", eventType, ear);
  ws.textAll(json);
}

void setup(){
  Serial.begin(115200);
  Serial.println("\n=== AudioScope Pro v3 ===");

  dbMutex = xSemaphoreCreateMutex();
  if(!LittleFS.begin(true)){
    Serial.println("[FS] ERROR montando LittleFS");
  } else {
    Serial.println("[FS] LittleFS OK");
    if(!LittleFS.exists(DB_FILE)){
      File f = LittleFS.open(DB_FILE,"w");
      f.print("{\"patients\":[],\"sessions\":[]}");
      f.close();
      Serial.println("[FS] DB creada");
    }
  }

  // ── Inicializar microSD ──
  initSD();

  pinMode(BTN_OD, INPUT_PULLUP); pinMode(BTN_OI, INPUT_PULLUP);
  pinMode(LED_OD, OUTPUT); pinMode(LED_OI, OUTPUT); pinMode(LED_WIFI, OUTPUT);
  digitalWrite(LED_OD, LOW); digitalWrite(LED_OI, LOW); digitalWrite(LED_WIFI, LOW);

  // ── Levantar Access Point ──
  WiFi.mode(WIFI_AP);
  WiFi.softAPConfig(AP_IP, AP_GATEWAY, AP_SUBNET);
  WiFi.softAP(AP_SSID, AP_PASS);
  Serial.printf("[AP] SSID : %s\n", AP_SSID);
  Serial.printf("[AP] Clave: %s\n", AP_PASS);
  Serial.printf("[AP] URL  : http://%s\n", AP_IP.toString().c_str());
  digitalWrite(LED_WIFI, HIGH);

  ws.onEvent(onWsEvent);
  server.addHandler(&ws);

  server.on("/api/db", HTTP_GET, [](AsyncWebServerRequest* req){
    String db = readDB();
    req->send(200, "application/json", db);
  });

  server.on("/api/db", HTTP_POST,
    [](AsyncWebServerRequest* req){},
    NULL,
    [](AsyncWebServerRequest* req, uint8_t* data, size_t len, size_t index, size_t total){
      static String body;
      if(index == 0) body = "";
      for(size_t i=0;i<len;i++) body += (char)data[i];
      if(index + len == total){
        if(writeDB(body)){
          req->send(200,"application/json","{\"ok\":true}");
          ws.textAll("{\"type\":\"db_updated\"}");
          Serial.println("[API] DB actualizada");
        } else {
          req->send(500,"application/json","{\"ok\":false}");
        }
      }
    }
  );

  server.on("/api/patient", HTTP_POST,
    [](AsyncWebServerRequest* req){},
    NULL,
    [](AsyncWebServerRequest* req, uint8_t* data, size_t len, size_t index, size_t total){
      static String body;
      if(index==0) body="";
      for(size_t i=0;i<len;i++) body+=(char)data[i];
      if(index+len==total){
        DynamicJsonDocument doc(8192);
        if(deserializeJson(doc,body)){ req->send(400,"application/json","{\"ok\":false}"); return; }
        String dbStr = readDB();
        DynamicJsonDocument db(65536);
        deserializeJson(db, dbStr);
        JsonArray patients = db["patients"].as<JsonArray>();
        String newId = doc["id"].as<String>();
        bool found = false;
        for(JsonObject p : patients){
          if(p["id"].as<String>() == newId){ p.set(doc.as<JsonObject>()); found=true; break; }
        }
        if(!found) patients.add(doc.as<JsonObject>());
        String out; serializeJson(db,out);
        if(writeDB(out)){
          req->send(200,"application/json","{\"ok\":true}");
          ws.textAll("{\"type\":\"db_updated\"}");
        } else { req->send(500,"application/json","{\"ok\":false}"); }
      }
    }
  );

  server.on("/api/session", HTTP_POST,
    [](AsyncWebServerRequest* req){},
    NULL,
    [](AsyncWebServerRequest* req, uint8_t* data, size_t len, size_t index, size_t total){
      static String body;
      if(index==0) body="";
      for(size_t i=0;i<len;i++) body+=(char)data[i];
      if(index+len==total){
        DynamicJsonDocument doc(16384);
        if(deserializeJson(doc,body)){ req->send(400,"application/json","{\"ok\":false}"); return; }
        String dbStr = readDB();
        DynamicJsonDocument db(65536);
        deserializeJson(db, dbStr);
        db["sessions"].as<JsonArray>().add(doc.as<JsonObject>());
        String out; serializeJson(db,out);
        if(writeDB(out)){
          req->send(200,"application/json","{\"ok\":true}");
          ws.textAll("{\"type\":\"db_updated\"}");
        } else { req->send(500,"application/json","{\"ok\":false}"); }
      }
    }
  );

  server.on("/api/patient", HTTP_DELETE, [](AsyncWebServerRequest* req){
    if(!req->hasParam("id")){ req->send(400,"application/json","{\"ok\":false}"); return; }
    String id = req->getParam("id")->value();
    String dbStr = readDB();
    DynamicJsonDocument db(65536);
    deserializeJson(db,dbStr);
    JsonArray pts = db["patients"].as<JsonArray>();
    JsonArray ses = db["sessions"].as<JsonArray>();
    for(int i=pts.size()-1;i>=0;i--) if(pts[i]["id"].as<String>()==id) pts.remove(i);
    for(int i=ses.size()-1;i>=0;i--) if(ses[i]["patientId"].as<String>()==id) ses.remove(i);
    String out; serializeJson(db,out);
    if(writeDB(out)){
      req->send(200,"application/json","{\"ok\":true}");
      ws.textAll("{\"type\":\"db_updated\"}");
    } else { req->send(500,"application/json","{\"ok\":false}"); }
  });

  server.on("/api/session", HTTP_DELETE, [](AsyncWebServerRequest* req){
    if(!req->hasParam("id")){ req->send(400,"application/json","{\"ok\":false}"); return; }
    String id = req->getParam("id")->value();
    String dbStr = readDB();
    DynamicJsonDocument db(65536);
    deserializeJson(db,dbStr);
    JsonArray ses = db["sessions"].as<JsonArray>();
    for(int i=ses.size()-1;i>=0;i--) if(ses[i]["id"].as<String>()==id) ses.remove(i);
    String out; serializeJson(db,out);
    if(writeDB(out)){
      req->send(200,"application/json","{\"ok\":true}");
      ws.textAll("{\"type\":\"db_updated\"}");
    } else { req->send(500,"application/json","{\"ok\":false}"); }
  });

  server.on("/api/info", HTTP_GET, [](AsyncWebServerRequest* req){
    char json[200];
    snprintf(json,sizeof(json),
      "{\"total\":%u,\"used\":%u,\"free\":%u,\"sd\":%s,\"sdSize\":%llu}",
      LittleFS.totalBytes(), LittleFS.usedBytes(),
      LittleFS.totalBytes()-LittleFS.usedBytes(),
      sdDisponible ? "true" : "false",
      sdDisponible ? SD.cardSize() : 0ULL);
    req->send(200,"application/json",json);
  });

  server.on("/", HTTP_GET, [](AsyncWebServerRequest* req){
    AsyncWebServerResponse* response = req->beginChunkedResponse("text/html",
      [](uint8_t* buffer, size_t maxLen, size_t index) -> size_t {
        const char* parts[] = { HTML_1, HTML_2, HTML_3, HTML_4 };
        size_t sizes[4];
        for(int i=0;i<4;i++) sizes[i] = strlen_P(parts[i]);
        size_t offset = index;
        for(int i = 0; i < 4; i++){
          if(offset < sizes[i]){
            size_t available = sizes[i] - offset;
            size_t toSend = min(available, maxLen);
            memcpy_P(buffer, parts[i] + offset, toSend);
            return toSend;
          }
          offset -= sizes[i];
        }
        return 0;
      }
    );
    response->addHeader("Cache-Control", "no-cache");
    req->send(response);
  });

  server.on("/status", HTTP_GET, [](AsyncWebServerRequest* req){
    char json[80];
    snprintf(json, sizeof(json), "{\"ip\":\"%s\",\"clients\":%u}", AP_IP.toString().c_str(), ws.count());
    req->send(200, "application/json", json);
  });

  server.onNotFound([](AsyncWebServerRequest* req){
    req->send(404, "text/plain", "Not Found");
  });

  server.begin();
  Serial.println("[HTTP] Listo");
}

void loop(){
  ws.cleanupClients();
  unsigned long now = millis();

  bool rawOD = (touchRead(BTN_OD) < TOUCH_THRESHOLD);
  if(rawOD != lastRawOD) lastDebounceOD = now;
  if((now - lastDebounceOD) > DEBOUNCE_MS && rawOD != stableOD){
    stableOD = rawOD;
    if(stableOD == true){ digitalWrite(LED_OD, HIGH); sendButtonEvent("right","btn_press"); Serial.println("[OD] PRESIONADO"); }
    else { digitalWrite(LED_OD, LOW); sendButtonEvent("right","btn_release"); }
  }
  lastRawOD = rawOD;

  bool rawOI = (touchRead(BTN_OI) < TOUCH_THRESHOLD);
  if(rawOI != lastRawOI) lastDebounceOI = now;
  if((now - lastDebounceOI) > DEBOUNCE_MS && rawOI != stableOI){
    stableOI = rawOI;
    if(stableOI == true){ digitalWrite(LED_OI, HIGH); sendButtonEvent("left","btn_press"); Serial.println("[OI] PRESIONADO"); }
    else { digitalWrite(LED_OI, LOW); sendButtonEvent("left","btn_release"); }
  }
  lastRawOI = rawOI;

  delay(1);
}
