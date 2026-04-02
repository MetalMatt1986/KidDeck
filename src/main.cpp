#include <TFT_eSPI.h>
#include <XPT2046_Touchscreen.h>
#include <SPI.h>
#include <esp_now.h>
#include <WiFi.h>

// ── Touch (HSPI bus on CYD) ─────────────────────────────────
#define TOUCH_CS   33
#define TOUCH_IRQ  36
#define TOUCH_MOSI 32
#define TOUCH_MISO 39
#define TOUCH_CLK  25

// ── Touch calibration — tweak if taps feel off ──────────────
#define TOUCH_X_MIN  280
#define TOUCH_X_MAX 3800
#define TOUCH_Y_MIN  280
#define TOUCH_Y_MAX 3800

SPIClass touchSPI(HSPI);
XPT2046_Touchscreen touch(TOUCH_CS, TOUCH_IRQ);

// ── Display ──────────────────────────────────────────────────
TFT_eSPI tft = TFT_eSPI();
#define SCREEN_W 320
#define SCREEN_H 240

// ── Palette ──────────────────────────────────────────────────
#define COL_BG     0x1082
#define COL_CARD   0x2104
#define COL_ACCENT 0x07FF
#define COL_GREEN  0x07E0
#define COL_RED    0xF800
#define COL_YELLOW 0xFFE0
#define COL_WHITE  0xFFFF
#define COL_LTGRAY 0xC618
#define COL_DKGRAY 0x4208
#define COL_PURPLE 0xF81F
#define COL_ORANGE 0xFD20

// ════════════════════════════════════════════════════════════
//  ESP-NOW
// ════════════════════════════════════════════════════════════
uint8_t broadcastMAC[6] = {0xFF,0xFF,0xFF,0xFF,0xFF,0xFF};
uint8_t peerMAC[6]      = {0};
bool    peerPaired       = false;

enum PacketType : uint8_t {
  PKT_HELLO      = 0,
  PKT_MSG        = 1,
  PKT_REACT_GO   = 2,
  PKT_REACT_TIME = 3,
  PKT_DRAW_CHUNK = 4,
  PKT_DRAW_END   = 5,
  PKT_HANG_WORD  = 6,
  PKT_HANG_GUESS = 7,
  PKT_ML_Q       = 8,
  PKT_ML_A       = 9,
  PKT_ML_SHOW    = 10,
};

struct Packet {
  PacketType type;
  uint16_t   len;
  uint8_t    data[240];
};

volatile bool rxFlag = false;
Packet rxPacket;

void onReceive(const uint8_t *mac, const uint8_t *inData, int inLen) {
  memcpy(&rxPacket, inData, min(inLen, (int)sizeof(rxPacket)));
  if (!peerPaired) {
    memcpy(peerMAC, mac, 6);
    esp_now_peer_info_t pi = {};
    memcpy(pi.peer_addr, mac, 6);
    pi.encrypt = false;
    if (!esp_now_is_peer_exist(mac)) esp_now_add_peer(&pi);
    peerPaired = true;
  }
  rxFlag = true;
}

void sendPkt(Packet &p) {
  uint8_t *dest = peerPaired ? peerMAC : broadcastMAC;
  esp_now_send(dest, (uint8_t *)&p, sizeof(Packet));
}

void sendSimple(PacketType t) {
  Packet p; p.type = t; p.len = 0;
  sendPkt(p);
}

// ════════════════════════════════════════════════════════════
//  TOUCH HELPERS
// ════════════════════════════════════════════════════════════
struct Pt { int x, y; bool on; };

Pt getTouch() {
  Pt p = {0, 0, false};
  if (touch.tirqTouched() && touch.touched()) {
    TS_Point r = touch.getPoint();
    p.x  = constrain(map(r.x, TOUCH_X_MIN, TOUCH_X_MAX, 0, SCREEN_W-1), 0, SCREEN_W-1);
    p.y  = constrain(map(r.y, TOUCH_Y_MIN, TOUCH_Y_MAX, 0, SCREEN_H-1), 0, SCREEN_H-1);
    p.on = true;
  }
  return p;
}

unsigned long lastTouchMs = 0;
bool debounce(int ms = 180) {
  if (millis() - lastTouchMs > (unsigned long)ms) {
    lastTouchMs = millis();
    return true;
  }
  return false;
}

bool inBox(Pt p, int x, int y, int w, int h) {
  return p.on && p.x >= x && p.x <= x+w && p.y >= y && p.y <= y+h;
}

// ════════════════════════════════════════════════════════════
//  SHARED KEYBOARD
//  Returns: true  → SEND was pressed (result in `typed`)
//           false → still typing
//  Also updates `typed` as keys are pressed.
// ════════════════════════════════════════════════════════════
const char *KB_ROW[] = {"QWERTYUIOP", "ASDFGHJKL", "ZXCVBNM"};
#define KB_KW  28
#define KB_KH  26
#define KB_SP   2
#define KB_Y0  88

void kbDraw(const String &typed, const char *title, int maxLen) {
  tft.fillScreen(COL_BG);

  // Title
  tft.setTextColor(COL_LTGRAY); tft.setTextSize(1);
  tft.setCursor(4, 4); tft.print(title);

  // Input box
  tft.drawRect(4, 16, SCREEN_W-8, 24, COL_ACCENT);
  tft.setTextColor(COL_ACCENT); tft.setTextSize(2);
  tft.setCursor(8, 21); tft.print(typed);
  // Blinking cursor placeholder
  int cx = 8 + typed.length() * 12;
  if (cx < SCREEN_W-10) tft.fillRect(cx, 21, 2, 16, COL_ACCENT);

  // Key rows
  for (int row = 0; row < 3; row++) {
    const char *keys = KB_ROW[row];
    int nk    = strlen(keys);
    int rowW  = nk * (KB_KW + KB_SP) - KB_SP;
    int startX = (SCREEN_W - rowW) / 2;
    int y = KB_Y0 + row * (KB_KH + KB_SP);
    for (int k = 0; k < nk; k++) {
      int x = startX + k * (KB_KW + KB_SP);
      tft.fillRoundRect(x, y, KB_KW, KB_KH, 3, COL_CARD);
      tft.drawRoundRect(x, y, KB_KW, KB_KH, 3, COL_LTGRAY);
      tft.setTextColor(COL_WHITE); tft.setTextSize(1);
      tft.setCursor(x + KB_KW/2 - 3, y + KB_KH/2 - 4);
      tft.print(keys[k]);
    }
  }

  // Bottom row: SPACE / DEL / SEND
  int by = KB_Y0 + 3*(KB_KH + KB_SP) + 4;
  tft.fillRoundRect(4,   by, 110, KB_KH, 3, COL_CARD);
  tft.drawRoundRect(4,   by, 110, KB_KH, 3, COL_LTGRAY);
  tft.setTextColor(COL_WHITE); tft.setTextSize(1);
  tft.setCursor(40, by+9); tft.print("SPACE");

  tft.fillRoundRect(120, by,  90, KB_KH, 3, COL_DKGRAY);
  tft.drawRoundRect(120, by,  90, KB_KH, 3, COL_LTGRAY);
  tft.setCursor(134, by+9); tft.print("< DEL");

  tft.fillRoundRect(216, by, 100, KB_KH, 3, COL_GREEN);
  tft.setTextColor(COL_BG);
  tft.setCursor(240, by+9); tft.print("DONE");
}

// Partial redraw — only the input line (fast)
void kbRedrawInput(const String &typed) {
  tft.fillRect(5, 17, SCREEN_W-12, 22, COL_BG);
  tft.setTextColor(COL_ACCENT); tft.setTextSize(2);
  tft.setCursor(8, 21); tft.print(typed);
  int cx = 8 + typed.length() * 12;
  if (cx < SCREEN_W-10) tft.fillRect(cx, 21, 2, 16, COL_ACCENT);
}

bool kbTick(String &typed, int maxLen) {
  Pt p = getTouch();
  if (!p.on || !debounce(150)) return false;

  int by = KB_Y0 + 3*(KB_KH + KB_SP) + 4;

  if (inBox(p, 216, by, 100, KB_KH)) return true;   // DONE
  if (inBox(p,   4, by, 110, KB_KH)) {               // SPACE
    if ((int)typed.length() < maxLen) { typed += ' '; kbRedrawInput(typed); }
    return false;
  }
  if (inBox(p, 120, by, 90, KB_KH)) {                // DEL
    if (typed.length() > 0) { typed.remove(typed.length()-1); kbRedrawInput(typed); }
    return false;
  }

  for (int row = 0; row < 3; row++) {
    const char *keys = KB_ROW[row];
    int nk     = strlen(keys);
    int rowW   = nk * (KB_KW + KB_SP) - KB_SP;
    int startX = (SCREEN_W - rowW) / 2;
    int y = KB_Y0 + row * (KB_KH + KB_SP);
    for (int k = 0; k < nk; k++) {
      int x = startX + k * (KB_KW + KB_SP);
      if (inBox(p, x, y, KB_KW, KB_KH)) {
        if ((int)typed.length() < maxLen) { typed += keys[k]; kbRedrawInput(typed); }
        return false;
      }
    }
  }
  return false;
}

// ════════════════════════════════════════════════════════════
//  APP ENUM
// ════════════════════════════════════════════════════════════
enum AppID { APP_HOME, APP_MESSENGER, APP_REACTION, APP_DRAWING, APP_HANGMAN, APP_MADLIBS };
AppID curApp = APP_HOME;

// ════════════════════════════════════════════════════════════
//  HOME MENU
// ════════════════════════════════════════════════════════════
struct IconDef { const char *label; const char *abbr; uint16_t col; AppID id; };
const IconDef ICONS[] = {
  {"Chat",    "MSG", COL_ACCENT,  APP_MESSENGER},
  {"React!",  "ZAP", COL_YELLOW,  APP_REACTION},
  {"Draw",    "PEN", COL_PURPLE,  APP_DRAWING},
  {"Hangman", "ABC", COL_GREEN,   APP_HANGMAN},
  {"MadLibs", "LOL", COL_ORANGE,  APP_MADLIBS},
};
#define N_ICONS 5

// Grid positions: 3 top, 2 bottom centred
int iconX[N_ICONS] = {6,  106, 206,  56, 156};
int iconY[N_ICONS] = {30,  30,  30, 140, 140};
#define ICON_W 94
#define ICON_H 96

void drawHome() {
  tft.fillScreen(COL_BG);
  tft.setTextColor(COL_ACCENT); tft.setTextSize(2);
  tft.setCursor(72, 6); tft.print("KID DECK");

  // Link status
  tft.fillCircle(SCREEN_W-10, 10, 6, peerPaired ? COL_GREEN : COL_RED);
  tft.setTextSize(1); tft.setTextColor(COL_LTGRAY);
  tft.setCursor(SCREEN_W-78, 5);
  tft.print(peerPaired ? "LINKED " : "SOLO   ");

  for (int i = 0; i < N_ICONS; i++) {
    tft.fillRoundRect(iconX[i], iconY[i], ICON_W, ICON_H, 10, ICONS[i].col);
    tft.setTextColor(COL_BG); tft.setTextSize(2);
    int abbrW = strlen(ICONS[i].abbr) * 12;
    tft.setCursor(iconX[i] + (ICON_W-abbrW)/2, iconY[i]+24);
    tft.print(ICONS[i].abbr);
    tft.setTextSize(1);
    int labW = strlen(ICONS[i].label) * 6;
    tft.setCursor(iconX[i] + (ICON_W-labW)/2, iconY[i]+60);
    tft.print(ICONS[i].label);
  }
}

AppID homeTick() {
  Pt p = getTouch();
  if (!p.on || !debounce()) return APP_HOME;
  for (int i = 0; i < N_ICONS; i++)
    if (inBox(p, iconX[i], iconY[i], ICON_W, ICON_H)) return ICONS[i].id;
  return APP_HOME;
}

// Utility: draw a standard app header bar with HOME button
void drawHeader(const char *title, uint16_t col) {
  tft.fillRect(0, 0, SCREEN_W, 22, col);
  tft.setTextColor(COL_BG); tft.setTextSize(1);
  tft.setCursor(4, 7); tft.print(title);
  tft.fillRoundRect(SCREEN_W-44, 3, 40, 16, 3, COL_BG);
  tft.setTextColor(col); tft.setCursor(SCREEN_W-40, 7); tft.print("HOME");
}

bool tapHome(Pt p) { return inBox(p, SCREEN_W-44, 3, 40, 16); }

// ════════════════════════════════════════════════════════════
//  MESSENGER
// ════════════════════════════════════════════════════════════
#define MSG_LINES 7
String  msgHist[MSG_LINES];
bool    msgMine[MSG_LINES];
int     msgCount   = 0;
bool    msgInKb    = false;
bool    msgDirty   = true;
String  msgTyped   = "";

void msgAppend(const String &txt, bool mine) {
  if (msgCount < MSG_LINES) {
    msgHist[msgCount] = txt; msgMine[msgCount] = mine; msgCount++;
  } else {
    for (int i = 1; i < MSG_LINES; i++) { msgHist[i-1]=msgHist[i]; msgMine[i-1]=msgMine[i]; }
    msgHist[MSG_LINES-1] = txt; msgMine[MSG_LINES-1] = mine;
  }
}

void drawMessenger() {
  tft.fillScreen(COL_BG);
  drawHeader("MESSENGER", COL_ACCENT);
  for (int i = 0; i < msgCount; i++) {
    int y = 26 + i*24;
    int bw = min((int)msgHist[i].length()*6+10, 230);
    int bx = msgMine[i] ? SCREEN_W-bw-4 : 4;
    tft.fillRoundRect(bx, y, bw, 18, 4, msgMine[i] ? COL_ACCENT : COL_DKGRAY);
    tft.setTextColor(msgMine[i] ? COL_BG : COL_WHITE); tft.setTextSize(1);
    String disp = msgHist[i]; if (disp.length()>32) disp=disp.substring(0,32);
    tft.setCursor(bx+4, y+5); tft.print(disp);
  }
  // TYPE button
  tft.fillRoundRect(4, SCREEN_H-30, SCREEN_W-8, 26, 5, COL_CARD);
  tft.drawRoundRect(4, SCREEN_H-30, SCREEN_W-8, 26, 5, COL_ACCENT);
  tft.setTextColor(COL_ACCENT); tft.setTextSize(1);
  tft.setCursor(130, SCREEN_H-19); tft.print("TAP TO TYPE");
}

void msgSetup()  { msgInKb = false; msgDirty = true; }

bool msgTick() {
  if (rxFlag && rxPacket.type == PKT_MSG) {
    rxFlag = false;
    msgAppend(String((char*)rxPacket.data), false);
    if (!msgInKb) msgDirty = true;
  }

  if (msgInKb) {
    bool done = kbTick(msgTyped, 32);
    if (done) {
      if (msgTyped.length() > 0) {
        msgTyped.toUpperCase();
        Packet pkt; pkt.type = PKT_MSG; pkt.len = msgTyped.length()+1;
        memcpy(pkt.data, msgTyped.c_str(), pkt.len);
        sendPkt(pkt);
        msgAppend(msgTyped, true);
        msgTyped = "";
      }
      msgInKb  = false;
      msgDirty = true;
    }
    return false;
  }

  if (msgDirty) { drawMessenger(); msgDirty = false; }

  Pt p = getTouch();
  if (!p.on || !debounce()) return false;
  if (tapHome(p)) return true;
  if (inBox(p, 4, SCREEN_H-30, SCREEN_W-8, 26)) {
    kbDraw(msgTyped, "TYPE YOUR MESSAGE (32 chars max)", 32);
    msgInKb = true;
  }
  return false;
}

// ════════════════════════════════════════════════════════════
//  REACTION DUEL
// ════════════════════════════════════════════════════════════
enum RState { R_MENU, R_COUNTDOWN, R_WAIT_GO, R_GO, R_RESULT };
RState      rState     = R_MENU;
bool        rIsHost    = false;
unsigned long rTimer   = 0;
unsigned long rMyMs    = 0;
unsigned long rTheirMs = 0;
bool        rGotTheir  = false;
bool        rDirty     = true;

void rSetup() { rState = R_MENU; rDirty = true; rGotTheir = false; rMyMs = 0; rTheirMs = 0; }

bool rTick() {
  if (rxFlag) {
    if (rxPacket.type == PKT_REACT_GO && rState == R_WAIT_GO) {
      rTimer = millis(); rState = R_GO; rDirty = true;
    }
    if (rxPacket.type == PKT_REACT_TIME) {
      memcpy(&rTheirMs, rxPacket.data, 4);
      rGotTheir = true; rDirty = true;
    }
    rxFlag = false;
  }

  switch (rState) {
    // ── Menu ──────────────────────────────────────────────
    case R_MENU:
      if (rDirty) {
        tft.fillScreen(COL_BG);
        drawHeader("REACTION DUEL", COL_YELLOW);
        tft.setTextColor(COL_WHITE); tft.setTextSize(2);
        tft.setCursor(28, 50); tft.print("Tap when it goes GREEN.");
        tft.setTextSize(1); tft.setTextColor(COL_LTGRAY);
        tft.setCursor(20, 85); tft.print("One device must be HOST to start.");
        tft.fillRoundRect(60, 130, 200, 50, 8, COL_YELLOW);
        tft.setTextColor(COL_BG); tft.setTextSize(2);
        tft.setCursor(90, 150); tft.print("BE HOST");
        rDirty = false;
      }
      {
        Pt p = getTouch();
        if (!p.on || !debounce()) break;
        if (tapHome(p)) return true;
        if (inBox(p, 60, 130, 200, 50)) {
          rIsHost = true; rState = R_COUNTDOWN;
          rTimer  = millis(); rDirty = true;
        }
      }
      break;

    // ── Countdown (host only) ─────────────────────────────
    case R_COUNTDOWN: {
      int sec = 3 - (int)((millis()-rTimer)/1000);
      if (sec < 0) sec = 0;
      static int lastSec = -1;
      if (sec != lastSec) {
        lastSec = sec;
        tft.fillScreen(COL_BG);
        tft.setTextColor(COL_YELLOW); tft.setTextSize(10);
        String s = String(sec);
        tft.setCursor(SCREEN_W/2 - s.length()*30, 60); tft.print(s);
      }
      if ((millis()-rTimer) >= 3000) {
        // Random delay then fire GO
        unsigned long wait = random(1000, 4000);
        tft.fillScreen(0x000F);
        tft.setTextColor(COL_WHITE); tft.setTextSize(2);
        tft.setCursor(50,100); tft.print("GET READY...");
        delay(wait);
        // Check for false-start (finger still down)
        if (touch.touched()) {
          tft.fillScreen(COL_RED);
          tft.setTextColor(COL_WHITE); tft.setTextSize(3);
          tft.setCursor(40,90); tft.print("TOO EARLY!");
          delay(2000); rState = R_MENU; rDirty = true; break;
        }
        sendSimple(PKT_REACT_GO);
        rTimer = millis(); rState = R_GO; rDirty = true;
      }
      break;
    }

    // ── Guest waits for GO ────────────────────────────────
    case R_WAIT_GO:
      if (rDirty) {
        tft.fillScreen(0x000F);
        tft.setTextColor(COL_WHITE); tft.setTextSize(2);
        tft.setCursor(50, 100); tft.print("WAITING...");
        rDirty = false;
      }
      break;

    // ── GO! ───────────────────────────────────────────────
    case R_GO:
      if (rDirty) {
        tft.fillScreen(COL_GREEN);
        tft.setTextColor(COL_BG); tft.setTextSize(7);
        tft.setCursor(60, 70); tft.print("TAP!");
        rDirty = false;
      }
      {
        Pt p = getTouch();
        if (p.on && debounce(30)) {
          rMyMs = millis() - rTimer;
          Packet pkt; pkt.type = PKT_REACT_TIME; pkt.len = 4;
          memcpy(pkt.data, &rMyMs, 4); sendPkt(pkt);
          rState = R_RESULT; rDirty = true;
        }
      }
      break;

    // ── Result ────────────────────────────────────────────
    case R_RESULT:
      if (rDirty) {
        tft.fillScreen(COL_BG);
        drawHeader("RESULT", COL_YELLOW);
        tft.setTextColor(COL_ACCENT); tft.setTextSize(1);
        tft.setCursor(10, 32); tft.print("YOUR TIME:");
        tft.setTextSize(3); tft.setTextColor(COL_WHITE);
        tft.setCursor(10, 48); tft.print(rMyMs); tft.print(" ms");
        if (rGotTheir) {
          tft.setTextColor(COL_LTGRAY); tft.setTextSize(1);
          tft.setCursor(10, 96); tft.print("THEIR TIME:");
          tft.setTextSize(3); tft.setTextColor(COL_WHITE);
          tft.setCursor(10,112); tft.print(rTheirMs); tft.print(" ms");
          bool won = rMyMs < rTheirMs;
          tft.setTextSize(2); tft.setTextColor(won ? COL_GREEN : COL_RED);
          tft.setCursor(70,160); tft.print(won ? "YOU WIN! " : "YOU LOSE!");
        } else {
          tft.setTextColor(COL_LTGRAY); tft.setTextSize(1);
          tft.setCursor(10,100); tft.print("Waiting for other player...");
        }
        tft.fillRoundRect(80, 200, 160, 32, 6, COL_YELLOW);
        tft.setTextColor(COL_BG); tft.setTextSize(1);
        tft.setCursor(110, 213); tft.print("PLAY AGAIN");
        rDirty = false;
      }
      {
        // Refresh if their time just arrived
        if (rGotTheir) { rDirty = true; rGotTheir = false; } // one refresh
        Pt p = getTouch();
        if (!p.on || !debounce()) break;
        if (tapHome(p)) return true;
        if (inBox(p, 80, 200, 160, 32)) rSetup();
      }
      break;
  }
  return false;
}

// ════════════════════════════════════════════════════════════
//  DRAW PASS
// ════════════════════════════════════════════════════════════
#define CANVAS_Y  44
#define CANVAS_H  (SCREEN_H - CANVAS_Y)
#define MAX_PTS  900

struct SPt { uint16_t x, y; bool newStroke; };
SPt  myPts[MAX_PTS],  rxPts[MAX_PTS];
int  myPtN = 0,       rxPtN = 0;
bool drawMyTurn  = true;
bool drawWaiting = false;
bool drawDirty   = true;
uint16_t drawCol = COL_WHITE;
bool drawPrevTouched = false;

uint16_t DRAW_COLS[] = {COL_WHITE, COL_RED, COL_GREEN, COL_YELLOW, COL_PURPLE, COL_ACCENT, COL_ORANGE, COL_LTGRAY};
#define N_DRAW_COLS 8

void drawCanvasAll() {
  tft.fillRect(0, CANVAS_Y, SCREEN_W, CANVAS_H, COL_BG);
  auto replayStrokes = [](SPt *pts, int n, uint16_t col) {
    for (int i = 0; i < n; i++) {
      if (i == 0 || pts[i].newStroke)
        tft.drawPixel(pts[i].x, pts[i].y + CANVAS_Y, col);
      else
        tft.drawLine(pts[i-1].x, pts[i-1].y+CANVAS_Y, pts[i].x, pts[i].y+CANVAS_Y, col);
    }
  };
  replayStrokes(rxPts, rxPtN, COL_LTGRAY);
  replayStrokes(myPts, myPtN, drawCol);
}

void drawToolbar() {
  tft.fillRect(0, 22, SCREEN_W, 22, COL_CARD);
  if (drawMyTurn) {
    for (int i = 0; i < N_DRAW_COLS; i++) {
      int x = 2 + i*22;
      tft.fillRect(x, 24, 18, 18, DRAW_COLS[i]);
      if (DRAW_COLS[i] == drawCol) tft.drawRect(x-1, 23, 20, 20, COL_WHITE);
    }
    tft.fillRoundRect(SCREEN_W-108, 25, 50, 16, 3, COL_RED);
    tft.setTextColor(COL_WHITE); tft.setTextSize(1);
    tft.setCursor(SCREEN_W-102, 30); tft.print("CLEAR");
    tft.fillRoundRect(SCREEN_W-54,  25, 50, 16, 3, COL_GREEN);
    tft.setTextColor(COL_BG);
    tft.setCursor(SCREEN_W-48, 30); tft.print("SEND");
  } else {
    tft.setTextColor(COL_LTGRAY); tft.setTextSize(1);
    tft.setCursor(4, 30);
    tft.print(drawWaiting ? "Sent! Waiting for friend to add on..." : "Friend is drawing...");
  }
}

void drawSetup() {
  myPtN=0; rxPtN=0; drawMyTurn=true; drawWaiting=false; drawDirty=true; drawPrevTouched=false;
}

bool drawTick() {
  if (rxFlag) {
    if (rxPacket.type == PKT_DRAW_CHUNK) {
      int n = rxPacket.len / 5;
      uint8_t *d = rxPacket.data;
      for (int i = 0; i < n && rxPtN < MAX_PTS; i++) {
        uint16_t x,y; uint8_t ns;
        memcpy(&x,d,2); d+=2; memcpy(&y,d,2); d+=2; ns=*d++;
        rxPts[rxPtN++] = {x, y, (bool)ns};
      }
      drawDirty = true;
    }
    if (rxPacket.type == PKT_DRAW_END) {
      drawMyTurn=true; drawWaiting=false; drawDirty=true;
    }
    rxFlag = false;
  }

  if (drawDirty) {
    if (drawDirty) { // full redraw
      tft.fillScreen(COL_BG);
      drawHeader("DRAW PASS", COL_PURPLE);
      drawToolbar();
      drawCanvasAll();
    }
    drawDirty = false;
  }

  Pt p = getTouch();
  if (p.on && debounce(400) && tapHome(p)) return true;

  if (!drawMyTurn) { drawPrevTouched = false; return false; }

  if (p.on) {
    // Toolbar area
    if (p.y >= 22 && p.y < CANVAS_Y) {
      if (!debounce(200)) { drawPrevTouched = false; return false; }
      // Color swatches
      for (int i = 0; i < N_DRAW_COLS; i++) {
        if (inBox(p, 2+i*22, 24, 18, 18)) {
          drawCol = DRAW_COLS[i]; drawToolbar(); return false;
        }
      }
      if (inBox(p, SCREEN_W-108, 25, 50, 16)) { // CLEAR
        myPtN=0; drawCanvasAll(); return false;
      }
      if (inBox(p, SCREEN_W-54, 25, 50, 16)) { // SEND
        int idx = 0;
        while (idx < myPtN) {
          Packet pkt; pkt.type = PKT_DRAW_CHUNK;
          uint8_t *d = pkt.data; int n=0;
          while (idx < myPtN && n < 48) {
            memcpy(d,&myPts[idx].x,2); d+=2;
            memcpy(d,&myPts[idx].y,2); d+=2;
            *d++ = myPts[idx].newStroke ? 1:0;
            idx++; n++;
          }
          pkt.len = n*5; sendPkt(pkt); delay(15);
        }
        sendSimple(PKT_DRAW_END);
        drawMyTurn=false; drawWaiting=true; drawDirty=true;
        return false;
      }
      drawPrevTouched = false;
      return false;
    }

    // Canvas drawing
    if (p.y >= CANVAS_Y && myPtN < MAX_PTS) {
      uint16_t cx = p.x, cy = p.y - CANVAS_Y;
      bool newSt = !drawPrevTouched;
      myPts[myPtN++] = {cx, cy, newSt};
      if (newSt) tft.drawPixel(cx, cy+CANVAS_Y, drawCol);
      else if (myPtN >= 2) {
        auto &prev = myPts[myPtN-2];
        tft.drawLine(prev.x, prev.y+CANVAS_Y, cx, cy+CANVAS_Y, drawCol);
      }
    }
    drawPrevTouched = true;
  } else {
    drawPrevTouched = false;
  }
  return false;
}

// ════════════════════════════════════════════════════════════
//  HANGMAN
// ════════════════════════════════════════════════════════════
#define HANG_MAX 20
char   hangWord[HANG_MAX+1] = "";
bool   hangGuessed[26]       = {};
int    hangWrong             = 0;
bool   hangIsSetter          = false;
bool   hangOver              = false;
bool   hangWon               = false;
bool   hangDirty             = true;
bool   hangInKb              = false;
String hangTyped             = "";

enum HState { H_MENU, H_SET, H_PLAY, H_DONE };
HState hState = H_MENU;

void hangSetup() {
  memset(hangWord,0,sizeof(hangWord));
  memset(hangGuessed,0,sizeof(hangGuessed));
  hangWrong=0; hangOver=false; hangWon=false;
  hangDirty=true; hangInKb=false; hangTyped="";
  hState=H_MENU;
}

void drawGallows(int w) {
  int bx=18, by=28;
  tft.drawFastHLine(bx,     by+110, 60, COL_WHITE);
  tft.drawFastVLine(bx+30,  by,     110, COL_WHITE);
  tft.drawFastHLine(bx+30,  by,     40, COL_WHITE);
  tft.drawFastVLine(bx+70,  by,     18, COL_WHITE);
  if (w>0) tft.drawCircle(bx+70, by+26, 8, COL_RED);
  if (w>1) tft.drawFastVLine(bx+70, by+34, 22, COL_RED);
  if (w>2) tft.drawLine(bx+70, by+40, bx+55, by+54, COL_RED);
  if (w>3) tft.drawLine(bx+70, by+40, bx+85, by+54, COL_RED);
  if (w>4) tft.drawLine(bx+70, by+56, bx+58, by+72, COL_RED);
  if (w>5) tft.drawLine(bx+70, by+56, bx+82, by+72, COL_RED);
}

void drawHangPlay() {
  tft.fillScreen(COL_BG);
  drawHeader("HANGMAN", COL_GREEN);
  drawGallows(hangWrong);

  // Word blanks / letters
  int wlen = strlen(hangWord);
  int startX = 130, y=30;
  tft.setTextSize(2);
  for (int i = 0; i < wlen && startX + i*15 < SCREEN_W-4; i++) {
    int x = startX + i*15;
    char c = hangWord[i];
    if (c==' ' || hangGuessed[c-'A']) {
      tft.setTextColor(COL_WHITE); tft.setCursor(x, y); tft.print(c==' '?' ':c);
    } else {
      tft.drawFastHLine(x, y+18, 12, COL_LTGRAY);
    }
  }

  // Wrong count
  tft.setTextColor(hangWrong>=5?COL_RED:COL_LTGRAY); tft.setTextSize(1);
  tft.setCursor(130, 56); tft.print("Misses: "); tft.print(hangWrong); tft.print("/6");

  // Alphabet grid (4 rows of 7, then 5)
  const char *alpha = "ABCDEFGHIJKLMNOPQRSTUVWXYZ";
  for (int i = 0; i < 26; i++) {
    int col = i%7, row = i/7;
    int x = 130 + col*27, gY = 70 + row*24;
    bool used = hangGuessed[i];
    tft.fillRoundRect(x, gY, 24, 20, 2, used ? COL_DKGRAY : COL_CARD);
    tft.setTextColor(used ? COL_DKGRAY : COL_WHITE); tft.setTextSize(1);
    tft.setCursor(x+8, gY+6); tft.print(alpha[i]);
  }

  if (hangIsSetter) {
    tft.setTextColor(COL_LTGRAY); tft.setTextSize(1);
    tft.setCursor(130, 170); tft.print("You set the word.");
    tft.setCursor(130, 182); tft.print("Watching...");
  }
}

bool hangTick() {
  if (rxFlag) {
    if (rxPacket.type == PKT_HANG_WORD && !hangIsSetter) {
      memcpy(hangWord, rxPacket.data, HANG_MAX+1);
      hState = H_PLAY; hangDirty = true;
    }
    if (rxPacket.type == PKT_HANG_GUESS && hangIsSetter && hState == H_PLAY) {
      char ltr = rxPacket.data[0];
      hangGuessed[ltr-'A'] = true;
      bool found = false;
      for (int i=0; hangWord[i]; i++) if (hangWord[i]==ltr) found=true;
      if (!found) hangWrong++;
      bool allDone = true;
      for (int i=0; hangWord[i]; i++)
        if (hangWord[i]!=' ' && !hangGuessed[hangWord[i]-'A']) { allDone=false; break; }
      if (allDone) { hangWon=true; hangOver=true; }
      if (hangWrong>=6) hangOver=true;
      hangDirty = true;
    }
    rxFlag = false;
  }

  switch (hState) {
    case H_MENU:
      if (hangDirty) {
        tft.fillScreen(COL_BG);
        drawHeader("HANGMAN", COL_GREEN);
        tft.setTextColor(COL_WHITE); tft.setTextSize(2);
        tft.setCursor(30, 55); tft.print("Choose your role:");
        tft.fillRoundRect(40, 100, 240, 42, 8, COL_GREEN);
        tft.setTextColor(COL_BG); tft.setTextSize(1);
        tft.setCursor(80, 117); tft.print("I SET THE WORD");
        tft.fillRoundRect(40, 152, 240, 42, 8, COL_ACCENT);
        tft.setCursor(80, 169); tft.print("I WILL GUESS");
        hangDirty = false;
      }
      {
        Pt p = getTouch();
        if (!p.on || !debounce()) break;
        if (tapHome(p)) return true;
        if (inBox(p, 40,100,240,42)) {
          hangIsSetter=true; hState=H_SET;
          kbDraw(hangTyped,"TYPE THE WORD (20 chars, letters/spaces)",20);
          hangInKb=true; hangDirty=true;
        } else if (inBox(p,40,152,240,42)) {
          hangIsSetter=false;
          hState=H_PLAY; hangDirty=true;
          tft.fillScreen(COL_BG);
          tft.setTextColor(COL_LTGRAY); tft.setTextSize(2);
          tft.setCursor(30,100); tft.print("Waiting for word...");
        }
      }
      break;

    case H_SET:
      if (hangInKb) {
        bool done = kbTick(hangTyped, 20);
        if (done && hangTyped.length()>0) {
          hangTyped.toUpperCase();
          hangTyped.toCharArray(hangWord, HANG_MAX+1);
          Packet pkt; pkt.type=PKT_HANG_WORD; pkt.len=HANG_MAX+1;
          memcpy(pkt.data, hangWord, HANG_MAX+1); sendPkt(pkt);
          hangInKb=false; hState=H_PLAY; hangDirty=true;
        }
      }
      break;

    case H_PLAY:
      if (hangOver) { hState=H_DONE; hangDirty=true; break; }
      if (hangDirty) { drawHangPlay(); hangDirty=false; }
      if (!hangIsSetter) {
        Pt p = getTouch();
        if (!p.on || !debounce(150)) break;
        if (tapHome(p)) return true;
        const char *alpha = "ABCDEFGHIJKLMNOPQRSTUVWXYZ";
        for (int i = 0; i < 26; i++) {
          int col=i%7, row=i/7;
          int x=130+col*27, gY=70+row*24;
          if (inBox(p,x,gY,24,20) && !hangGuessed[i]) {
            hangGuessed[i]=true;
            bool found=false;
            for (int j=0; hangWord[j]; j++) if (hangWord[j]==alpha[i]) found=true;
            if (!found) hangWrong++;
            bool allDone=true;
            for (int j=0; hangWord[j]; j++)
              if (hangWord[j]!=' '&&!hangGuessed[hangWord[j]-'A']) { allDone=false; break; }
            if (allDone){hangWon=true;hangOver=true;}
            if (hangWrong>=6) hangOver=true;
            Packet pkt; pkt.type=PKT_HANG_GUESS; pkt.len=1;
            pkt.data[0]=alpha[i]; sendPkt(pkt);
            hangDirty=true; break;
          }
        }
      }
      break;

    case H_DONE:
      if (hangDirty) {
        tft.fillScreen(hangWon ? COL_GREEN : COL_RED);
        tft.setTextColor(COL_BG); tft.setTextSize(3);
        tft.setCursor(50,55); tft.print(hangWon?"YOU WIN!":"YOU LOSE");
        tft.setTextSize(1); tft.setCursor(20,115); tft.print("The word was:");
        tft.setTextSize(2); tft.setCursor(20,130); tft.print(hangWord);
        drawGallows(hangWrong);
        tft.fillRoundRect(80,192,160,34,8,COL_BG);
        tft.setTextColor(COL_WHITE); tft.setTextSize(1);
        tft.setCursor(112,207); tft.print("PLAY AGAIN");
        hangDirty=false;
      }
      {
        Pt p = getTouch();
        if (!p.on || !debounce()) break;
        if (inBox(p,80,192,160,34)) hangSetup();
      }
      break;
  }
  return false;
}

// ════════════════════════════════════════════════════════════
//  MAD LIBS
// ════════════════════════════════════════════════════════════
struct MLDef {
  const char *title;
  const char *story;        // pipe | = newline, {N} = fill-in
  const char *prompts[8];
  int numSlots;
};

const MLDef ML_DATA[] = {
  { "Space Adventure",
    "Captain {0} blasted off in a {1} rocket.|The alien said {2} and ate a {3}.|"
    "They zoomed past {4} planets, then landed|on a {5} moon made of {6}!",
    {"a NAME","an ADJECTIVE","an EXCLAMATION","a FOOD","a NUMBER","an ADJECTIVE","a MATERIAL"}, 7
  },
  { "The Weird Picnic",
    "We packed {0} sandwiches and {1} juice.|A {2} squirrel stole our {3} and sprinted|"
    "{4} miles up a {5} tree. We chased|it yelling {6}! The end.",
    {"an ADJECTIVE","an ADJECTIVE","an ADJECTIVE","a FOOD","a NUMBER","an ADJECTIVE","an EXCLAMATION"}, 7
  },
  { "Dinosaur School",
    "T-Rex forgot his {0} at home today.|Mrs. {1} the teacher was SO {2}.|"
    "At lunch he ate {3} {4}s. Gross!|After school he {5} all the way home.",
    {"a SCHOOL SUPPLY","a FUNNY NAME","an ADJECTIVE","a NUMBER","a FOOD","a VERB (past tense)"}, 6
  },
  { "Robot Vacation",
    "ROBO-{0} went on vacation to {1}.|It ate {2} ice cream and {3} nachos.|"
    "A {4} bird stole its {5}. ROBO screamed|{6} and blasted off to space!",
    {"a NAME","a PLACE","an ADJECTIVE","an ADJECTIVE","an ADJECTIVE","an OBJECT","an EXCLAMATION"}, 7
  },
  { "The Magic Backpack",
    "One day {0} found a {1} backpack.|Inside was a {2}, a {3}, and a live {4}.|"
    "They used the {2} to {5} the teacher.|Everyone yelled {6} and went home early.",
    {"a NAME","an ADJECTIVE","an OBJECT","another OBJECT","an ANIMAL","a VERB","an EXCLAMATION"}, 7
  },
};
#define N_ML 5

int    mlIdx     = 0;
String mlAnswers[8];
int    mlSlot    = 0;
bool   mlPicker  = false;
bool   mlDirty   = true;
bool   mlInKb    = false;
String mlTyped   = "";

enum MLState { ML_MENU, ML_PICK, ML_WAITING, ML_TYPE_ANS, ML_SHOW };
MLState mlState = ML_MENU;

void mlSetup() { mlState=ML_MENU; mlSlot=0; mlInKb=false; mlDirty=true; for(auto&a:mlAnswers) a=""; }

String mlBuild() {
  String s = ML_DATA[mlIdx].story;
  for (int i=0;i<ML_DATA[mlIdx].numSlots;i++) {
    String tok="{"+String(i)+"}";
    String rep="["+mlAnswers[i]+"]";
    s.replace(tok,rep);
  }
  return s;
}

void mlDrawResult() {
  tft.fillScreen(COL_BG);
  drawHeader(ML_DATA[mlIdx].title, COL_ORANGE);
  String story = mlBuild();
  tft.setTextSize(1); tft.setTextColor(COL_WHITE);
  int y=28; String line="";
  bool inBracket=false;
  for (int i=0;i<=(int)story.length();i++) {
    if (i==(int)story.length()||story[i]=='|') {
      tft.setCursor(4,y); tft.setTextColor(COL_WHITE);
      // Print char by char so we can highlight brackets
      for (int j=0;j<(int)line.length();j++) {
        if (line[j]=='[') { inBracket=true; tft.setTextColor(COL_ORANGE); continue; }
        if (line[j]==']') { inBracket=false; tft.setTextColor(COL_WHITE); continue; }
        tft.print(line[j]);
      }
      line=""; y+=22;
    } else { line+=story[i]; }
  }
  tft.fillRoundRect(80,210,160,24,6,COL_ORANGE);
  tft.setTextColor(COL_BG); tft.setCursor(104,217); tft.print("PLAY AGAIN");
}

bool mlTick() {
  if (rxFlag) {
    if (rxPacket.type == PKT_ML_Q) {
      mlIdx  = rxPacket.data[0];
      mlSlot = rxPacket.data[1];
      mlPicker = false;
      mlState = ML_TYPE_ANS;
      String prompt = "Give me "; prompt += ML_DATA[mlIdx].prompts[mlSlot];
      kbDraw(mlTyped, prompt.c_str(), 14);
      mlInKb=true; mlDirty=true;
    }
    if (rxPacket.type == PKT_ML_A) {
      mlAnswers[mlSlot] = String((char*)rxPacket.data);
      mlSlot++;
      if (mlSlot >= ML_DATA[mlIdx].numSlots) {
        sendSimple(PKT_ML_SHOW);
        mlState=ML_SHOW; mlDirty=true;
      } else {
        Packet pkt; pkt.type=PKT_ML_Q; pkt.len=2;
        pkt.data[0]=mlIdx; pkt.data[1]=mlSlot; sendPkt(pkt);
        mlState=ML_WAITING; mlDirty=true;
      }
    }
    if (rxPacket.type == PKT_ML_SHOW) { mlState=ML_SHOW; mlDirty=true; }
    rxFlag = false;
  }

  switch (mlState) {
    case ML_MENU:
      if (mlDirty) {
        tft.fillScreen(COL_BG);
        drawHeader("MAD LIBS", COL_ORANGE);
        tft.setTextColor(COL_WHITE); tft.setTextSize(2);
        tft.setCursor(30,50); tft.print("Who picks the story?");
        tft.fillRoundRect(40,96,240,40,8,COL_ORANGE);
        tft.setTextColor(COL_BG); tft.setTextSize(1);
        tft.setCursor(80,112); tft.print("I PICK THE STORY");
        tft.fillRoundRect(40,146,240,40,8,COL_ACCENT);
        tft.setCursor(80,162); tft.print("FRIEND PICKS");
        mlDirty=false;
      }
      {
        Pt p=getTouch(); if (!p.on||!debounce()) break;
        if (tapHome(p)) return true;
        if (inBox(p,40,96,240,40))  { mlPicker=true;  mlState=ML_PICK; mlDirty=true; }
        if (inBox(p,40,146,240,40)) { mlPicker=false; mlState=ML_WAITING; mlDirty=true; }
      }
      break;

    case ML_PICK:
      if (mlDirty) {
        tft.fillScreen(COL_BG);
        drawHeader("PICK A STORY", COL_ORANGE);
        for (int i=0;i<N_ML;i++) {
          tft.fillRoundRect(8,28+i*40,304,36,6,COL_CARD);
          tft.drawRoundRect(8,28+i*40,304,36,6,COL_ORANGE);
          tft.setTextColor(COL_WHITE); tft.setTextSize(1);
          tft.setCursor(14,38+i*40); tft.print(ML_DATA[i].title);
          tft.setTextColor(COL_LTGRAY);
          tft.setCursor(14,50+i*40); tft.print(ML_DATA[i].numSlots); tft.print(" blanks");
        }
        mlDirty=false;
      }
      {
        Pt p=getTouch(); if (!p.on||!debounce()) break;
        if (tapHome(p)) return true;
        for (int i=0;i<N_ML;i++) {
          if (inBox(p,8,28+i*40,304,36)) {
            mlIdx=i; mlSlot=0;
            Packet pkt; pkt.type=PKT_ML_Q; pkt.len=2;
            pkt.data[0]=mlIdx; pkt.data[1]=0; sendPkt(pkt);
            mlState=ML_WAITING; mlDirty=true; break;
          }
        }
      }
      break;

    case ML_WAITING:
      if (mlDirty) {
        tft.fillScreen(COL_BG);
        drawHeader("MAD LIBS", COL_ORANGE);
        tft.setTextColor(COL_WHITE); tft.setTextSize(1);
        tft.setCursor(20,80);
        if (mlPicker) {
          tft.print("Waiting for answer "); tft.print(mlSlot+1);
          tft.print("/"); tft.print(ML_DATA[mlIdx].numSlots);
          tft.setCursor(20,98); tft.print("Friend is typing...");
        } else {
          tft.print("Waiting for friend to pick a story...");
        }
        mlDirty=false;
      }
      break;

    case ML_TYPE_ANS:
      if (mlInKb) {
        bool done=kbTick(mlTyped,14);
        if (done && mlTyped.length()>0) {
          mlTyped.toUpperCase();
          mlAnswers[mlSlot]=mlTyped;
          Packet pkt; pkt.type=PKT_ML_A;
          memcpy(pkt.data,mlTyped.c_str(),mlTyped.length()+1);
          pkt.len=mlTyped.length()+1; sendPkt(pkt);
          mlTyped=""; mlInKb=false;
          mlState=ML_WAITING; mlDirty=true;
        }
      }
      break;

    case ML_SHOW:
      if (mlDirty) { mlDrawResult(); mlDirty=false; }
      {
        Pt p=getTouch(); if (!p.on||!debounce()) break;
        if (tapHome(p)) return true;
        if (inBox(p,80,210,160,24)) mlSetup();
      }
      break;
  }
  return false;
}

// ════════════════════════════════════════════════════════════
//  SETUP & LOOP
// ════════════════════════════════════════════════════════════
void setup() {
  Serial.begin(115200);

  // Display
  tft.init();
  tft.setRotation(1);   // landscape, USB on right
  tft.fillScreen(COL_BG);

  // Touch (HSPI)
  touchSPI.begin(TOUCH_CLK, TOUCH_MISO, TOUCH_MOSI, TOUCH_CS);
  touch.begin(touchSPI);
  touch.setRotation(1);

  // Splash
  tft.setTextColor(COL_ACCENT); tft.setTextSize(4);
  tft.setCursor(30, 70); tft.print("KID DECK");
  tft.setTextColor(COL_LTGRAY); tft.setTextSize(1);
  tft.setCursor(70,120); tft.print("Starting up...");

  // ESP-NOW
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  if (esp_now_init() != ESP_OK) {
    tft.setTextColor(COL_RED);
    tft.setCursor(70,140); tft.print("ESP-NOW FAILED");
    delay(4000);
  }
  esp_now_register_recv_cb(onReceive);

  // Register broadcast peer so we can send before pairing
  esp_now_peer_info_t bp = {};
  memcpy(bp.peer_addr, broadcastMAC, 6);
  bp.encrypt = false;
  esp_now_add_peer(&bp);

  // Announce ourselves
  sendSimple(PKT_HELLO);

  delay(1400);
  drawHome();
}

void loop() {
  // Handle pairing hello
  if (rxFlag && rxPacket.type == PKT_HELLO) {
    rxFlag = false;
    if (curApp == APP_HOME) {
      // Update link indicator
      tft.fillCircle(SCREEN_W-10, 10, 6, COL_GREEN);
      tft.fillRect(SCREEN_W-80,3,66,16,COL_BG);
      tft.setTextColor(COL_LTGRAY); tft.setTextSize(1);
      tft.setCursor(SCREEN_W-80,6); tft.print("LINKED");
    }
    // Reply so they also get linked
    if (!peerPaired) sendSimple(PKT_HELLO);
  }

  bool goHome = false;

  switch (curApp) {
    case APP_HOME: {
      AppID next = homeTick();
      if (next != APP_HOME) {
        curApp = next;
        switch (next) {
          case APP_MESSENGER: msgSetup();   break;
          case APP_REACTION:  rSetup();     break;
          case APP_DRAWING:   drawSetup();  break;
          case APP_HANGMAN:   hangSetup();  break;
          case APP_MADLIBS:   mlSetup();    break;
          default: break;
        }
      }
      break;
    }
    case APP_MESSENGER: goHome = msgTick();  break;
    case APP_REACTION:  goHome = rTick();    break;
    case APP_DRAWING:   goHome = drawTick(); break;
    case APP_HANGMAN:   goHome = hangTick(); break;
    case APP_MADLIBS:   goHome = mlTick();   break;
  }

  if (goHome) {
    curApp = APP_HOME;
    drawHome();
  }
}
