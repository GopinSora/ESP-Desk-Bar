/*
 * ============================================================================
 *  ESP8266 LED Matrix Light Bar  —  NodeMCU 1.0 (ESP-12F) + 4x MAX7219 8x8
 * ============================================================================
 *
 *  FEATURES
 *   - Clean mobile-friendly web UI (works from any phone/PC on same WiFi)
 *   - Custom text: scrolling or still, speed + brightness control
 *   - Text is saved to EEPROM -> restored automatically after power-off
 *   - Clock mode: STILL (non-moving) time, 12-hour format, synced via
 *     internet NTP. Top-right corner pixel lights up = PM.
 *   - Built-in games playable from the browser: DINO (jump) and SNAKE (d-pad)
 *
 *  WIRING (MAX7219 4-in-1 FC-16 module -> NodeMCU)
 *   ------------------------------------------------
 *   VCC  -> VU / 5V   (use a proper 5V supply, 4 modules can draw ~600mA+)
 *   GND  -> GND
 *   DIN  -> D7  (GPIO13, hardware SPI MOSI - fixed)
 *   CLK  -> D5  (GPIO14, hardware SPI SCK  - fixed)
 *   CS   -> D6  (GPIO12, changeable below)
 *
 *  LIBRARIES (Arduino IDE -> Library Manager)
 *   - "MD_Parola"  by majicDesigns  (installs MD_MAX72XX dependency too)
 *   Board: "NodeMCU 1.0 (ESP-12E Module)"  (ESP8266 core by esp8266.com)
 *
 *  SETUP
 *   1. Enter your WiFi name + password below (WIFI_SSID / WIFI_PASS).
 *   2. Upload. On boot the display scrolls its IP address once.
 *   3. Open that IP in a browser (e.g. http://192.168.1.50).
 *      If WiFi fails, it creates hotspot "LightBar" (pass: 12345678),
 *      then open http://192.168.4.1  (clock won't sync without internet).
 *
 *  If text appears MIRRORED or SCRAMBLED, change HARDWARE_TYPE below to
 *  one of: FC16_HW (default/common), PAROLA_HW, GENERIC_HW, ICSTATION_HW.
 * ============================================================================
 */

#include <ESP8266WiFi.h>
#include <ESP8266WebServer.h>
#include <EEPROM.h>
#include <time.h>
#include <sys/time.h>
#include <MD_Parola.h>
#include <MD_MAX72xx.h>
#include <SPI.h>

// ----------------------------- USER SETTINGS --------------------------------
const char* WIFI_SSID = "YOUR_WIFI_NAME";      // <<< CHANGE THIS
const char* WIFI_PASS = "YOUR_WIFI_PASSWORD";  // <<< CHANGE THIS

#define HARDWARE_TYPE MD_MAX72XX::FC16_HW
#define MAX_DEVICES   4          // four 8x8 modules chained
#define CS_PIN        D6         // GPIO12
// -----------------------------------------------------------------------------

#define COLS (MAX_DEVICES * 8)   // 32
#define ROWS 8

MD_Parola P = MD_Parola(HARDWARE_TYPE, CS_PIN, MAX_DEVICES);
MD_MAX72XX* mx;                  // raw pixel access for games / clock extras
ESP8266WebServer server(80);

// ------------------------------- persisted config ---------------------------
struct Config {
  uint8_t magic;                 // 0x43 = valid (bump when struct layout changes)
  uint8_t mode;                  // 0 = text, 1 = clock (mode restored on boot)
  uint8_t scroll;                // 1 = scrolling text, 0 = still text
  uint8_t speed;                 // 1..10
  uint8_t bright;                // text/games brightness 0..15
  uint8_t cbright;               // clock brightness 0..15 (separate setting)
  int16_t tzMin;                 // timezone offset from UTC in minutes
  char    msg[64];
};
Config cfg;

// ------------------------------- runtime state ------------------------------
enum Mode { MODE_BOOT, MODE_TEXT, MODE_CLOCK, MODE_DINO, MODE_SNAKE, MODE_OVER };
Mode mode = MODE_BOOT;
Mode lastGame = MODE_DINO;       // which game to restart after game over

char bootBuf[48];
char clockBuf[12];
char overBuf[16];
bool pmFlag = false;
uint16_t lastScore = 0;

// ------------------------------- pixel helper -------------------------------
// x = 0 is the LEFT edge of the display. If your games/clock-dot appear
// mirrored left-right, change "COLS - 1 - x" to just "x".
void setPix(int x, int y, bool on) {
  if (x < 0 || x >= COLS || y < 0 || y >= ROWS) return;
  mx->setPoint(y, COLS - 1 - x, on);
}

void frameBegin() {
  mx->control(MD_MAX72XX::UPDATE, MD_MAX72XX::OFF);
  mx->clear();
}
void frameEnd() {
  mx->control(MD_MAX72XX::UPDATE, MD_MAX72XX::ON);
}

// ------------------------------- EEPROM -------------------------------------
void saveConfig() {
  EEPROM.put(0, cfg);
  EEPROM.commit();
}

void loadConfig() {
  EEPROM.get(0, cfg);
  if (cfg.magic != 0x43) {                    // first boot -> defaults
    cfg.magic  = 0x43;
    cfg.mode   = 0;
    cfg.scroll = 1;
    cfg.speed  = 5;
    cfg.bright = 4;
    cfg.cbright = 2;
    cfg.tzMin  = 330;                         // IST (UTC+5:30). Change via web UI.
    strncpy(cfg.msg, "HELLO!", sizeof(cfg.msg));
    saveConfig();
  }
  cfg.msg[sizeof(cfg.msg) - 1] = 0;
}

// ------------------------------- clock --------------------------------------
void applyTimezone() {
  configTime(cfg.tzMin * 60, 0, "pool.ntp.org", "time.google.com", "time.nist.gov");
}

// The first sync attempt often fires before DNS is ready and then stalls,
// leaving the clock stuck at "--:--". Re-kick SNTP until it succeeds.
void ntpKeepAlive() {
  static uint32_t lastTry = 0;
  if (timeSynced() || WiFi.status() != WL_CONNECTED) return;
  if (millis() - lastTry < 15000) return;
  lastTry = millis();
  Serial.println("NTP not synced yet, retrying...");
  applyTimezone();
}

bool timeSynced() {
  return time(nullptr) > 1600000000;          // sane epoch = NTP has synced
}

void buildClockStr() {
  if (!timeSynced()) {
    strcpy(clockBuf, "--:--");
    pmFlag = false;
    return;
  }
  time_t now = time(nullptr);
  struct tm t;
  localtime_r(&now, &t);
  int h = t.tm_hour % 12;
  if (h == 0) h = 12;
  pmFlag = (t.tm_hour >= 12);
  char colon = (t.tm_sec % 2) ? ':' : ' ';    // gentle blinking colon
  snprintf(clockBuf, sizeof(clockBuf), "%d%c%02d", h, colon, t.tm_min);
}

void clockLoop() {
  static uint32_t last = 0;
  if (millis() - last >= 500) {
    last = millis();
    buildClockStr();
    P.displayText(clockBuf, PA_CENTER, 0, 0, PA_PRINT, PA_NO_EFFECT);
    P.displayReset();
  }
  if (P.displayAnimate()) {
    setPix(COLS - 1, 0, pmFlag);              // top-right dot = PM indicator
  }
}

// ------------------------------- DINO game ----------------------------------
struct {
  int8_t   y;                                 // current jump height (0 = ground)
  int8_t   jumpIdx;                           // -1 = on ground
  uint8_t  obsX[3];                           // obstacle columns, 255 = inactive
  uint8_t  obsH[3];                           // obstacle heights (2 or 3)
  int8_t   spawnIn;
  uint16_t score;
  uint16_t stepMs;
  uint32_t last;
} dino;

const int8_t JUMP_ARC[] = {1, 2, 3, 4, 4, 4, 4, 3, 2, 1};
#define DINO_X 3                              // dino occupies columns 3..4

void dinoStart() {
  dino.y = 0; dino.jumpIdx = -1;
  for (int i = 0; i < 3; i++) dino.obsX[i] = 255;
  dino.spawnIn = 10;
  dino.score = 0;
  dino.stepMs = 80;
  dino.last = millis();
  mode = MODE_DINO; lastGame = MODE_DINO;
  P.displayClear();
  P.setIntensity(cfg.bright);
}

void gameOver(uint16_t score) {
  lastScore = score;
  mode = MODE_OVER;
  snprintf(overBuf, sizeof(overBuf), "S:%u", score);
  P.displayClear();
  P.displayText(overBuf, PA_CENTER, 0, 0, PA_PRINT, PA_NO_EFFECT);
  P.displayReset();
}

void dinoDraw() {
  frameBegin();
  for (int i = 0; i < 3; i++) {               // cacti
    if (dino.obsX[i] == 255) continue;
    for (int r = ROWS - dino.obsH[i]; r < ROWS; r++)
      setPix(dino.obsX[i], r, true);
  }
  int bottom = 7 - dino.y;                    // dino: 2 wide x 3 tall
  for (int r = bottom - 2; r <= bottom; r++) {
    setPix(DINO_X, r, true);
    setPix(DINO_X + 1, r, true);
  }
  setPix(DINO_X + 2, bottom - 2, true);       // little head/nose pixel
  frameEnd();
}

void dinoLoop() {
  if (millis() - dino.last < dino.stepMs) return;
  dino.last = millis();

  if (dino.jumpIdx >= 0) {                    // advance jump arc
    dino.y = JUMP_ARC[dino.jumpIdx++];
    if (dino.jumpIdx >= (int8_t)sizeof(JUMP_ARC)) { dino.jumpIdx = -1; dino.y = 0; }
  }

  for (int i = 0; i < 3; i++) {               // move obstacles left
    if (dino.obsX[i] == 255) continue;
    if (dino.obsX[i] == 0) {
      dino.obsX[i] = 255;
      dino.score++;
      dino.stepMs = max(38, 80 - (int)dino.score);   // speeds up
    } else dino.obsX[i]--;
  }

  if (--dino.spawnIn <= 0) {                  // spawn a new cactus
    for (int i = 0; i < 3; i++) {
      if (dino.obsX[i] == 255) {
        dino.obsX[i] = COLS - 1;
        dino.obsH[i] = random(2, 4);          // 2 or 3 tall
        break;
      }
    }
    dino.spawnIn = 14 + random(0, 12);
  }

  for (int i = 0; i < 3; i++) {               // collision check
    if (dino.obsX[i] >= DINO_X && dino.obsX[i] <= DINO_X + 1 &&
        dino.y < dino.obsH[i]) {
      gameOver(dino.score);
      return;
    }
  }
  dinoDraw();
}

void dinoJump() {
  if (dino.jumpIdx < 0) dino.jumpIdx = 0;
}

// ------------------------------- SNAKE game ---------------------------------
struct {
  uint8_t  body[120];                         // packed pos = y*32 + x
  uint8_t  len;
  int8_t   dx, dy;
  uint8_t  food;
  uint16_t score;
  uint32_t last;
  uint16_t stepMs;
} snakeG;

void snakeSpawnFood() {
  while (true) {
    uint8_t f = random(0, COLS * ROWS);
    bool onBody = false;
    for (int i = 0; i < snakeG.len; i++)
      if (snakeG.body[i] == f) { onBody = true; break; }
    if (!onBody) { snakeG.food = f; return; }
  }
}

void snakeStart() {
  snakeG.len = 3;
  snakeG.body[0] = 4 * 32 + 10;               // head at (10,4) heading right
  snakeG.body[1] = 4 * 32 + 9;
  snakeG.body[2] = 4 * 32 + 8;
  snakeG.dx = 1; snakeG.dy = 0;
  snakeG.score = 0;
  snakeG.stepMs = 180;
  snakeG.last = millis();
  snakeSpawnFood();
  mode = MODE_SNAKE; lastGame = MODE_SNAKE;
  P.displayClear();
  P.setIntensity(cfg.bright);
}

void snakeDraw() {
  frameBegin();
  for (int i = 0; i < snakeG.len; i++)
    setPix(snakeG.body[i] % 32, snakeG.body[i] / 32, true);
  if ((millis() / 250) % 2)                   // blinking food
    setPix(snakeG.food % 32, snakeG.food / 32, true);
  frameEnd();
}

void snakeLoop() {
  if (millis() - snakeG.last < snakeG.stepMs) { snakeDraw(); return; }
  snakeG.last = millis();

  int nx = (snakeG.body[0] % 32) + snakeG.dx;
  int ny = (snakeG.body[0] / 32) + snakeG.dy;
  if (nx < 0 || nx >= COLS || ny < 0 || ny >= ROWS) { gameOver(snakeG.score); return; }

  uint8_t np = ny * 32 + nx;
  for (int i = 0; i < snakeG.len - 1; i++)    // self collision (tail moves away)
    if (snakeG.body[i] == np) { gameOver(snakeG.score); return; }

  bool grow = (np == snakeG.food);
  if (grow && snakeG.len < sizeof(snakeG.body)) snakeG.len++;
  memmove(snakeG.body + 1, snakeG.body, snakeG.len - 1);
  snakeG.body[0] = np;

  if (grow) {
    snakeG.score++;
    snakeG.stepMs = max(80, 180 - snakeG.score * 8);
    snakeSpawnFood();
  }
  snakeDraw();
}

void snakeDir(int8_t dx, int8_t dy) {
  if (dx == -snakeG.dx && dy == -snakeG.dy) return;   // no instant reverse
  snakeG.dx = dx; snakeG.dy = dy;
}

// ------------------------------- mode switching -----------------------------
void startText() {
  mode = MODE_TEXT;
  P.displayClear();
  P.setIntensity(cfg.bright);
  P.setSpeed(210 - cfg.speed * 20);           // speed 1..10 -> delay 190..10ms
  if (cfg.scroll)
    P.displayText(cfg.msg, PA_CENTER, P.getSpeed(), 0, PA_SCROLL_LEFT, PA_SCROLL_LEFT);
  else
    P.displayText(cfg.msg, PA_CENTER, 0, 0, PA_PRINT, PA_NO_EFFECT);
  P.displayReset();
}

void startClock() {
  mode = MODE_CLOCK;
  P.displayClear();
  P.setIntensity(cfg.cbright);                // clock has its own brightness
}

void applySavedMode() {
  if (cfg.mode == 1) startClock();
  else startText();
}

// ------------------------------- web UI -------------------------------------
const char PAGE[] PROGMEM = R"rawliteral(
<!DOCTYPE html><html lang="en"><head>
<meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>LED Light Bar</title>
<style>
:root{--bg:#0f1218;--card:#1a1f2b;--acc:#ffb300;--txt:#e8eaf0;--mut:#8b93a7}
*{box-sizing:border-box;font-family:system-ui,Segoe UI,Roboto,sans-serif}
body{margin:0;background:var(--bg);color:var(--txt);padding:16px;max-width:520px;margin:auto}
h1{font-size:1.3rem;margin:8px 0 2px}h1 span{color:var(--acc)}
#stat{color:var(--mut);font-size:.85rem;margin-bottom:14px}
.card{background:var(--card);border-radius:14px;padding:16px;margin-bottom:14px}
.card h2{font-size:.95rem;margin:0 0 12px;color:var(--acc);text-transform:uppercase;letter-spacing:.06em}
input[type=text]{width:100%;padding:11px;border-radius:9px;border:1px solid #2c3446;background:#11151f;color:var(--txt);font-size:1rem}
.row{display:flex;align-items:center;gap:10px;margin-top:12px;flex-wrap:wrap}
.row label{font-size:.85rem;color:var(--mut);min-width:78px}
input[type=range]{flex:1;accent-color:var(--acc)}
select{padding:9px;border-radius:9px;border:1px solid #2c3446;background:#11151f;color:var(--txt);flex:1}
button{border:0;border-radius:10px;padding:11px 16px;font-size:.95rem;font-weight:600;cursor:pointer;background:#2c3446;color:var(--txt)}
button:active{transform:scale(.96)}
.primary{background:var(--acc);color:#111}
.wide{width:100%;margin-top:12px}
.games{display:flex;gap:10px}
.games button{flex:1}
#jump{width:100%;padding:22px;font-size:1.15rem;margin-top:12px;background:#2e7d32;color:#fff;display:none}
#pad{display:none;margin-top:12px;text-align:center}
#pad button{width:64px;height:52px;margin:3px;font-size:1.2rem}
.switch{display:flex;align-items:center;gap:8px;font-size:.9rem}
.hint{color:var(--mut);font-size:.75rem;margin-top:8px}
</style></head><body>
<h1>LED <span>Light Bar</span></h1>
<div id="stat">connecting…</div>

<div class="card"><h2>Message</h2>
<input type="text" id="msg" maxlength="63" placeholder="Type your text…">
<div class="row"><label class="switch"><input type="checkbox" id="sc" checked> Scroll</label></div>
<div class="row"><label>Speed</label><input type="range" id="sp" min="1" max="10" value="5"></div>
<div class="row"><label>Brightness</label><input type="range" id="br" min="0" max="15" value="4"></div>
<button class="primary wide" onclick="sendText()">Show on Display</button>
<div class="hint">Saved automatically — restored after power off.</div>
</div>

<div class="card"><h2>Clock</h2>
<div class="row"><label>Timezone</label>
<select id="tz">
<option value="330">India (UTC+5:30)</option><option value="0">UTC</option>
<option value="60">UTC+1</option><option value="120">UTC+2</option>
<option value="180">UTC+3</option><option value="240">UTC+4</option>
<option value="300">UTC+5</option><option value="345">UTC+5:45</option>
<option value="360">UTC+6</option><option value="420">UTC+7</option>
<option value="480">UTC+8</option><option value="540">UTC+9</option>
<option value="600">UTC+10</option><option value="-300">UTC-5</option>
<option value="-360">UTC-6</option><option value="-480">UTC-8</option>
</select></div>
<div class="row"><label>Brightness</label><input type="range" id="cbr" min="0" max="15" value="2" oninput="q('/cbright?v='+this.value)"></div>
<button class="primary wide" onclick="q('/clock?tz='+$('tz').value+'&bright='+$('cbr').value)">Show Clock</button>
<div class="hint">Still 12-hour time. Syncs via internet (NTP), or from this phone's clock when opening this page. Top-right dot = PM.</div>
</div>

<div class="card"><h2>Games</h2>
<div class="games">
<button onclick="startGame('dino')">🦖 Dino</button>
<button onclick="startGame('snake')">🐍 Snake</button>
<button onclick="q('/stop')">✖ Exit</button>
</div>
<button id="jump" onclick="q('/btn?b=jump')">JUMP&nbsp; (or press Space)</button>
<div id="pad">
<div><button onclick="q('/btn?b=up')">▲</button></div>
<div><button onclick="q('/btn?b=left')">◀</button>
<button onclick="q('/btn?b=down')">▼</button>
<button onclick="q('/btn?b=right')">▶</button></div>
<div class="hint">Arrow keys work too. After game over, press any control to restart.</div>
</div>
</div>

<script>
const $=id=>document.getElementById(id);
function q(u){fetch(u).catch(()=>{})}
function sendText(){
 q('/set?msg='+encodeURIComponent($('msg').value)
  +'&scroll='+($('sc').checked?1:0)+'&speed='+$('sp').value+'&bright='+$('br').value);
}
let g='';
function startGame(x){g=x;q('/game?g='+x);showPad();}
function showPad(){$('jump').style.display=(g==='dino')?'block':'none';
 $('pad').style.display=(g==='snake')?'block':'none';}
document.addEventListener('keydown',e=>{
 const k=e.key;
 if(k===' '){q('/btn?b=jump');e.preventDefault();}
 else if(k==='ArrowUp'){q('/btn?b=up');e.preventDefault();}
 else if(k==='ArrowDown'){q('/btn?b=down');e.preventDefault();}
 else if(k==='ArrowLeft'){q('/btn?b=left');e.preventDefault();}
 else if(k==='ArrowRight'){q('/btn?b=right');e.preventDefault();}
});
async function poll(){
 try{
  const j=await (await fetch('/status')).json();
  if(!j.synced)q('/settime?epoch='+Math.floor(Date.now()/1000));
  $('stat').textContent='Mode: '+j.mode
    +(j.synced?'  •  '+j.time:'  •  syncing time from this phone…')
    +(j.mode.startsWith('game')?'  •  Score: '+j.score:'');
  if(!poll.init){poll.init=1;$('msg').value=j.msg;$('sc').checked=j.scroll==1;
   $('sp').value=j.speed;$('br').value=j.bright;$('cbr').value=j.cbright;$('tz').value=j.tz;}
 }catch(e){$('stat').textContent='disconnected…';}
}
setInterval(poll,2500);poll();
</script></body></html>
)rawliteral";

// ------------------------------- HTTP handlers ------------------------------
const char* modeName() {
  switch (mode) {
    case MODE_TEXT:  return "text";
    case MODE_CLOCK: return "clock";
    case MODE_DINO:  return "game: dino";
    case MODE_SNAKE: return "game: snake";
    case MODE_OVER:  return "game over";
    default:         return "boot";
  }
}

void handleStatus() {
  buildClockStr();
  String j = "{\"mode\":\"" + String(modeName()) + "\",";
  j += "\"msg\":\"" + String(cfg.msg) + "\",";
  j += "\"scroll\":" + String(cfg.scroll) + ",";
  j += "\"speed\":" + String(cfg.speed) + ",";
  j += "\"bright\":" + String(cfg.bright) + ",";
  j += "\"cbright\":" + String(cfg.cbright) + ",";
  j += "\"tz\":" + String(cfg.tzMin) + ",";
  j += "\"synced\":" + String(timeSynced() ? 1 : 0) + ",";
  uint16_t sc = (mode == MODE_DINO) ? dino.score
              : (mode == MODE_SNAKE) ? snakeG.score : lastScore;
  j += "\"score\":" + String(sc) + ",";
  j += "\"time\":\"" + String(timeSynced() ? clockBuf : "") + "\"}";
  server.send(200, "application/json", j);
}

void handleSet() {
  if (server.hasArg("msg") && server.arg("msg").length() > 0)
    strncpy(cfg.msg, server.arg("msg").c_str(), sizeof(cfg.msg) - 1);
  if (server.hasArg("scroll")) cfg.scroll = server.arg("scroll").toInt() ? 1 : 0;
  if (server.hasArg("speed"))  cfg.speed  = constrain(server.arg("speed").toInt(), 1, 10);
  if (server.hasArg("bright")) cfg.bright = constrain(server.arg("bright").toInt(), 0, 15);
  cfg.mode = 0;                               // remember: text mode on next boot
  saveConfig();
  P.setIntensity(cfg.bright);
  startText();
  server.send(200, "text/plain", "OK");
}

void handleClock() {
  if (server.hasArg("tz")) {
    int16_t tz = server.arg("tz").toInt();
    if (tz != cfg.tzMin) { cfg.tzMin = tz; applyTimezone(); }
  }
  if (server.hasArg("bright"))
    cfg.cbright = constrain(server.arg("bright").toInt(), 0, 15);
  cfg.mode = 1;                               // remember: clock mode on next boot
  saveConfig();
  startClock();
  server.send(200, "text/plain", "OK");
}

// Phone/browser pushes its own clock here (UTC epoch seconds). Used as a
// fallback when NTP can't reach the internet - the web page calls this
// automatically whenever the ESP reports it has no time yet.
void handleSetTime() {
  if (server.hasArg("epoch")) {
    timeval tv = { (time_t)server.arg("epoch").toInt(), 0 };
    settimeofday(&tv, nullptr);               // tz offset still applied by localtime
    Serial.println("Time set from browser");
  }
  server.send(200, "text/plain", "OK");
}

void handleClockBright() {                    // live slider updates
  if (server.hasArg("v")) {
    cfg.cbright = constrain(server.arg("v").toInt(), 0, 15);
    saveConfig();
    if (mode == MODE_CLOCK) P.setIntensity(cfg.cbright);
  }
  server.send(200, "text/plain", "OK");
}

void handleGame() {
  String g = server.arg("g");
  if (g == "dino")       dinoStart();
  else if (g == "snake") snakeStart();
  server.send(200, "text/plain", "OK");
}

void handleBtn() {
  String b = server.arg("b");
  if (mode == MODE_OVER) {                    // any control restarts last game
    if (lastGame == MODE_DINO) dinoStart(); else snakeStart();
  } else if (mode == MODE_DINO && b == "jump") {
    dinoJump();
  } else if (mode == MODE_SNAKE) {
    if      (b == "up")    snakeDir(0, -1);
    else if (b == "down")  snakeDir(0, 1);
    else if (b == "left")  snakeDir(-1, 0);
    else if (b == "right") snakeDir(1, 0);
  }
  server.send(200, "text/plain", "OK");
}

void handleStop() {                           // exit game -> saved text/clock
  applySavedMode();
  server.send(200, "text/plain", "OK");
}

// ------------------------------- setup / loop -------------------------------
void setup() {
  Serial.begin(115200);
  randomSeed(analogRead(A0));

  EEPROM.begin(sizeof(Config) + 8);
  loadConfig();

  P.begin();
  mx = P.getGraphicObject();
  P.setIntensity(cfg.bright);
  P.displayClear();

  // --- WiFi: try home network, fall back to own hotspot ---
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.print("Connecting to WiFi");
  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 20000) {
    delay(250);
    Serial.print(".");
  }

  // Set timezone + start NTP in every case: even without internet the tz
  // offset must be configured so time pushed from the phone displays correctly.
  applyTimezone();

  String ip;
  if (WiFi.status() == WL_CONNECTED) {
    ip = WiFi.localIP().toString();
    Serial.println("\nConnected! IP: " + ip);
  } else {
    WiFi.mode(WIFI_AP);
    WiFi.softAP("LightBar", "12345678");
    ip = WiFi.softAPIP().toString();          // 192.168.4.1
    Serial.println("\nWiFi failed -> hotspot 'LightBar' pass '12345678', IP: " + ip);
  }

  server.on("/",       []() { server.send_P(200, "text/html", PAGE); });
  server.on("/status", handleStatus);
  server.on("/set",    handleSet);
  server.on("/clock",  handleClock);
  server.on("/cbright", handleClockBright);
  server.on("/settime", handleSetTime);
  server.on("/game",   handleGame);
  server.on("/btn",    handleBtn);
  server.on("/stop",   handleStop);
  server.begin();

  // scroll the IP once so the user knows where to connect
  snprintf(bootBuf, sizeof(bootBuf), "IP %s", ip.c_str());
  mode = MODE_BOOT;
  P.displayText(bootBuf, PA_CENTER, 30, 800, PA_SCROLL_LEFT, PA_SCROLL_LEFT);
  P.displayReset();
}

void loop() {
  server.handleClient();
  ntpKeepAlive();

  switch (mode) {
    case MODE_BOOT:
      if (P.displayAnimate()) applySavedMode();   // then restore saved content
      break;
    case MODE_TEXT:
      if (P.displayAnimate() && cfg.scroll) P.displayReset();  // loop scroll
      break;
    case MODE_CLOCK:
      clockLoop();
      break;
    case MODE_DINO:
      dinoLoop();
      break;
    case MODE_SNAKE:
      snakeLoop();
      break;
    case MODE_OVER:
      P.displayAnimate();                     // keep score on screen
      break;
  }
}
