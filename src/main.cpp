#include "config.h"
#include "credentials.h"

#include "firebase_controller.h"
#include <Bounce2.h>
#include <EEPROM.h>

#if defined(ESP8266)
#include <ArduinoOTA.h>
#include <ESP8266HTTPUpdateServer.h>
#include <ESP8266WebServer.h>
#include <ESP8266mDNS.h>
ESP8266WebServer server(80);
ESP8266HTTPUpdateServer httpUpdater(true);
#endif

Bounce debouncer = Bounce();
bool doorState = false;
bool netServices = false;
bool wifiHold = false;
unsigned long wifiUpSince = 0;

static const char PAGE_TOP[] PROGMEM = R"HTML(
<!DOCTYPE html><html lang="es"><head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>ZMSesame</title>
<style>
body{font-family:sans-serif;max-width:36rem;margin:1.5rem auto;padding:0 1rem;line-height:1.4}
h1{font-size:1.35rem} h2{font-size:1.05rem;margin-top:1.6rem}
label{display:block;margin:.7rem 0 .2rem}
input,select{font-size:1rem;padding:.4rem;width:100%;max-width:24rem;box-sizing:border-box}
button{font-size:1rem;padding:.65rem 1rem;margin-top:.6rem}
.note{color:#064}
</style></head><body>
<h1>ZMSesame</h1>
)HTML";

static const char PAGE_END[] PROGMEM = R"HTML(
<script>
setInterval(async()=>{
  try{
    const j=await (await fetch('/status')).json();
    document.getElementById('door').textContent=j.door;
    document.getElementById('pin').textContent=j.pin;
    document.getElementById('wifi').textContent=j.wifi;
  }catch(e){}
},2000);
</script>
</body></html>
)HTML";

struct __attribute__((packed)) Settings {
	uint32_t magic;
	uint8_t openIsHigh;
	uint16_t debounceMs;
	uint16_t wifiMinutes;
};

Settings settings;
bool reportPending = false;

static const uint32_t SETTINGS_MAGIC = 0x5A4D5301;

bool settingsValid(const Settings &s) {
	return s.magic == SETTINGS_MAGIC && s.openIsHigh <= 1 && s.debounceMs >= 10 &&
	       s.debounceMs <= 5000 && s.wifiMinutes >= 1 && s.wifiMinutes <= 180;
}

void saveSettings() {
	settings.magic = SETTINGS_MAGIC;
	EEPROM.put(0, settings);
	EEPROM.commit();
}

void loadSettings() {
	EEPROM.begin(sizeof(Settings));
	EEPROM.get(0, settings);
	if (!settingsValid(settings)) {
		settings.openIsHigh = DOOR_OPEN_IS_HIGH;
		settings.debounceMs = DEBOUNCE_MS;
		settings.wifiMinutes = WIFI_BOOT_MINUTES;
		saveSettings();
	}
}

unsigned long wifiWindowMs() {
	return (unsigned long)settings.wifiMinutes * 60UL * 1000UL;
}

bool doorIsOpen() {
	bool high = debouncer.read();
	return settings.openIsHigh ? high : !high;
}

void radioOff() {
	WiFi.setAutoReconnect(false);
	WiFi.disconnect(true);
	WiFi.mode(WIFI_OFF);
#if defined(ESP8266)
	WiFi.forceSleepBegin();
#endif
}

bool connectToWifi() {
#if defined(ESP8266)
	WiFi.forceSleepWake();
#endif
	WiFi.persistent(false);
	WiFi.setAutoReconnect(false);
	WiFi.mode(WIFI_STA);
#if defined(ESP8266)
	WiFi.hostname(OTA_HOSTNAME);
	WiFi.setSleepMode(WIFI_NONE_SLEEP);
#else
	WiFi.setSleep(false);
#endif
	WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

	Serial.print("Connecting to Wi-Fi");
	unsigned long start = millis();
	while (WiFi.status() != WL_CONNECTED) {
		if (millis() - start > 15000) {
			Serial.println();
			Serial.println("Wi-Fi timeout");
			return false;
		}
		Serial.print(".");
		delay(300);
	}
	Serial.println();
	Serial.print("Connected with IP: ");
	Serial.println(WiFi.localIP());
	return true;
}

void formatWifiStatus(char *out, size_t n) {
	if (!netServices) {
		snprintf(out, n, "apagada");
		return;
	}
	if (wifiHold) {
		snprintf(out, n, "mantenida hasta el reinicio");
		return;
	}
	unsigned long elapsed = millis() - wifiUpSince;
	unsigned long windowMs = wifiWindowMs();
	if (elapsed >= windowMs) {
		snprintf(out, n, "apagando");
		return;
	}
	unsigned long left = (windowMs - elapsed) / 1000UL;
	snprintf(out, n, "se apaga en %lu min %02lu s", left / 60UL, left % 60UL);
}

#if defined(ESP8266)
void handleHold() {
	wifiHold = server.hasArg("hold") && server.arg("hold") == "1";
	Serial.println(wifiHold ? "Wi-Fi hold on" : "Wi-Fi hold off");
	server.sendHeader("Location", "/");
	server.send(303, "text/plain", "See Other");
}

void handleStatus() {
	char wifiStatus[64];
	char json[192];
	formatWifiStatus(wifiStatus, sizeof(wifiStatus));
	snprintf(json, sizeof(json),
		 "{\"door\":\"%s\",\"pin\":\"%s\",\"wifi\":\"%s\"}",
		 doorIsOpen() ? "abierta" : "cerrada",
		 debouncer.read() ? "HIGH" : "LOW", wifiStatus);
	server.send(200, "application/json", json);
}

void handleConfig() {
	if (server.hasArg("polarity")) {
		settings.openIsHigh = server.arg("polarity") == "low" ? 0 : 1;
	}
	if (server.hasArg("debounce")) {
		int value = server.arg("debounce").toInt();
		if (value >= 10 && value <= 5000) {
			settings.debounceMs = value;
		}
	}
	if (server.hasArg("minutes")) {
		int value = server.arg("minutes").toInt();
		if (value >= 1 && value <= 180) {
			settings.wifiMinutes = value;
		}
	}
	saveSettings();
	debouncer.interval(settings.debounceMs);
	bool open = doorIsOpen();
	if (open != doorState) {
		doorState = open;
		reportPending = true;
	}
	server.sendHeader("Location", "/?saved=1");
	server.send(303, "text/plain", "See Other");
}

void handleRoot() {
	bool high = debouncer.read();
	bool open = doorIsOpen();
	char wifiStatus[64];
	static char body[2560];
	String ip = WiFi.localIP().toString();
	formatWifiStatus(wifiStatus, sizeof(wifiStatus));
	int written = snprintf(body, sizeof(body),
		 "%s"
		 "<p>Puerta: <b id=\"door\">%s</b></p>"
		 "<p>Nivel del pin: <b id=\"pin\">%s</b></p>"
		 "<p>WiFi: <span id=\"wifi\">%s</span></p>"
		 "<p>Dirección: <a href=\"http://%s.local/\">%s.local</a>"
		 " · <a id=\"ip\" href=\"http://%s/\">%s</a></p>"
		 "<form method=\"POST\" action=\"/wifi\">"
		 "<button type=\"submit\" name=\"hold\" value=\"%d\">%s</button>"
		 "</form>"
		 "<h2>Configuración</h2>"
		 "<form method=\"POST\" action=\"/config\">"
		 "<label for=\"polarity\">Polaridad</label>"
		 "<select id=\"polarity\" name=\"polarity\">"
		 "<option value=\"high\"%s>HIGH = abierta, LOW = cerrada</option>"
		 "<option value=\"low\"%s>LOW = abierta, HIGH = cerrada</option>"
		 "</select>"
		 "<label for=\"debounce\">Debounce (ms)</label>"
		 "<input id=\"debounce\" name=\"debounce\" type=\"number\" "
		 "min=\"10\" max=\"5000\" value=\"%u\" required>"
		 "<label for=\"minutes\">WiFi al arranque (min)</label>"
		 "<input id=\"minutes\" name=\"minutes\" type=\"number\" "
		 "min=\"1\" max=\"180\" value=\"%u\" required>"
		 "<button type=\"submit\">Guardar</button>"
		 "</form>"
		 "<h2>Firmware</h2>"
		 "<form method=\"POST\" action=\"/update\" enctype=\"multipart/form-data\">"
		 "<label for=\"firmware\">Binario (.bin)</label>"
		 "<input id=\"firmware\" name=\"firmware\" type=\"file\" "
		 "accept=\".bin,.bin.gz\" required>"
		 "<button type=\"submit\">Subir OTA</button>"
		 "</form>"
		 "<p>Pin %s (GPIO%d). Pull-up interno activo. "
		 "El archivo es firmware.bin. También vale OTA por el puerto 8266. "
		 "Lo guardado se conserva al reiniciar.</p>",
		 server.hasArg("saved") ? "<p class=\"note\">Guardado.</p>" : "",
		 open ? "abierta" : "cerrada", high ? "HIGH" : "LOW", wifiStatus,
		 OTA_HOSTNAME, OTA_HOSTNAME, ip.c_str(), ip.c_str(), wifiHold ? 0 : 1,
		 wifiHold ? "Volver a la cuenta atrás" : "Mantener WiFi",
		 settings.openIsHigh ? " selected" : "",
		 settings.openIsHigh ? "" : " selected",
		 (unsigned)settings.debounceMs, (unsigned)settings.wifiMinutes,
		 SWITCH_PIN_NAME, (int)SWITCH_PIN);
	if (written < 0 || written >= (int)sizeof(body)) {
		Serial.println("Page truncated");
	}

	server.sendHeader("Cache-Control", "no-store");
	server.setContentLength(CONTENT_LENGTH_UNKNOWN);
	server.send(200, "text/html; charset=utf-8", "");
	server.sendContent_P(PAGE_TOP);
	server.sendContent(body);
	server.sendContent_P(PAGE_END);
	server.sendContent("");
}

void startNetServices() {
	ArduinoOTA.setHostname(OTA_HOSTNAME);
	ArduinoOTA.onStart([]() { Serial.println("OTA start"); });
	ArduinoOTA.onEnd([]() { Serial.println("OTA end"); });
	ArduinoOTA.onError([](ota_error_t error) {
		Serial.printf("OTA error %u\n", (unsigned)error);
	});
	ArduinoOTA.begin();
	MDNS.addService("http", "tcp", 80);

	server.on("/", HTTP_GET, handleRoot);
	server.on("/status", HTTP_GET, handleStatus);
	server.on("/wifi", HTTP_POST, handleHold);
	server.on("/config", HTTP_POST, handleConfig);
	httpUpdater.setup(&server);
	server.begin();
	netServices = true;
	wifiUpSince = millis();

	Serial.print("Web: http://");
	Serial.print(WiFi.localIP());
	Serial.println("/");
	Serial.print("OTA: ");
	Serial.print(OTA_HOSTNAME);
	Serial.print(".local for ");
	Serial.print(settings.wifiMinutes);
	Serial.println(" min");
}

void stopNetServices() {
	server.stop();
	ArduinoOTA.end();
	netServices = false;
	wifiHold = false;
}
#endif

void reportDoor(bool open) {
	Serial.println(open ? "Door open" : "Door closed");
	bool borrowed = false;
	if (WiFi.status() != WL_CONNECTED) {
		if (!connectToWifi()) {
			radioOff();
			return;
		}
		borrowed = !netServices;
	}
	sendFirebase("ZMSDoor", open);
	if (borrowed) {
		radioOff();
		Serial.println("Wi-Fi off");
	}
}

void setup() {
	Serial.begin(115200);
	loadSettings();
	debouncer.attach(SWITCH_PIN, INPUT_PULLUP);
	debouncer.interval(settings.debounceMs);
	doorState = doorIsOpen();
	initFirebase();

	if (connectToWifi()) {
#if defined(ESP8266)
		startNetServices();
#else
		radioOff();
#endif
	} else {
		radioOff();
		Serial.println("No Wi-Fi, OTA unavailable");
	}
	Serial.println("Waiting for door");
}

void loop() {
	debouncer.update();
	bool open = doorIsOpen();
	if (open != doorState) {
		doorState = open;
		reportPending = true;
	}
	if (reportPending) {
		reportPending = false;
		reportDoor(doorState);
	}

#if defined(ESP8266)
	if (netServices) {
		ArduinoOTA.handle();
		server.handleClient();
		if (!wifiHold && millis() - wifiUpSince >= wifiWindowMs()) {
			Serial.println("Wi-Fi window ended");
			stopNetServices();
			radioOff();
		}
	}
#endif

	if (Serial.available()) {
		char data = Serial.read();
		if (data == 'O') {
			reportDoor(true);
		} else if (data == 'C') {
			reportDoor(false);
		}
	}
}
