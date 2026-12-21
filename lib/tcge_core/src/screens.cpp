#include "screens.h"

namespace tcge {

namespace {

std::string hostOf(const std::string& url) {
  const size_t p = url.find("://");
  return p == std::string::npos ? url : url.substr(p + 3);
}

// "WIFI:" QR payload: join the setup hotspot by scanning.
std::string wifiQr(const std::string& ssid, const std::string& pw) {
  auto esc = [](const std::string& s) {
    std::string o;
    for (char ch : s) {
      if (ch == '\\' || ch == ';' || ch == ',' || ch == ':' || ch == '"') o.push_back('\\');
      o.push_back(ch);
    }
    return o;
  };
  return "WIFI:T:WPA;S:" + esc(ssid) + ";P:" + esc(pw) + ";;";
}

// The largest QR that fits `box` px, centred; returns the y below it.
int qrBlock(Canvas& c, const std::string& text, int y, int box) {
  std::vector<uint8_t> qr;
  if (!makeQr(text, qr)) return y;
  const int n = qrSize(qr) + 8;
  int module = box / n;
  if (module < 1) module = 1;
  c.drawQr(qr, (c.width() - n * module) / 2, y, module);
  return y + n * module;
}

}  // namespace

void renderScreen(const ScreenModel& m, Canvas& c) {
  const int cx = c.width() / 2;
  const int wrap = c.width() - 40;
  c.clear();
  c.fillRect(0, 0, c.width(), 70, true);
  c.drawText(cx, 19, "TCGLense", 4, false);
  int y = 110;
  auto title = [&](const std::string& s) { y = c.drawWrapped(cx, y, s, 4, wrap) + 16; };
  auto text = [&](const std::string& s) { y = c.drawWrapped(cx, y, s, 2, wrap) + 14; };
  switch (m.screen) {
    case Shown::WifiSetup:
      title("Wi-Fi setup");
      text("Join this network with your phone, then follow the page that opens.");
      y = qrBlock(c, wifiQr(m.apSsid, m.apPassword), y, 300) + 14;
      y = c.drawWrapped(cx, y, m.apSsid, 3, wrap) + 4;
      y = c.drawWrapped(cx, y, m.apPassword, 3, wrap) + 16;
      text("No page? Open http://" + m.apIp);
      break;
    case Shown::SetupNeeded:
      title("No Wi-Fi set up");
      text("Press the power button to start the setup.");
      break;
    case Shown::Pairing:
      title("Pair this display");
      text("Scan the code, or enter it in TCGLense under Card displays:");
      y = qrBlock(c, m.verificationUrl, y, 380) + 20;
      c.drawText(cx, y, m.userCode, 7);
      y += 80;
      text(hostOf(m.server));
      break;
    case Shown::Unpaired:
      title("Not paired");
      text("Press the power button to get a pairing code.");
      text(hostOf(m.server));
      break;
    case Shown::Nothing:
      title(m.deviceName.empty() ? "Ready" : m.deviceName);
      text("Nothing to show yet.");
      text("Send a card from TCGLense, then press the power button to show it now. "
           "Otherwise it appears at the next check.");
      break;
    case Shown::Offline:
      title("Offline");
      text("Could not reach Wi-Fi or the server.");
      text(hostOf(m.server));
      text("Press the power button to try again. Hold it for 5 seconds while awake to change the Wi-Fi or the server.");
      break;
    case Shown::Error:
      title("Not supported");
      text("This server has no card displays. Its owner can turn them on with CARD_DISPLAYS_ENABLED=true.");
      text(hostOf(m.server));
      break;
    default:
      break;
  }
}

}  // namespace tcge
