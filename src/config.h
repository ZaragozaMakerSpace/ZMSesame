

// Wemos D1 mini D5 = GPIO14. Internal pull-up is on. A contact to GND
// reads LOW. With DOOR_OPEN_IS_HIGH, a released (HIGH) pin is open and a
// pin pulled to GND (LOW) is closed.
#define SWITCH_PIN D5
#define SWITCH_PIN_NAME "D5"
#define DEBOUNCE_MS 100
#define WIFI_BOOT_MINUTES 15
#define OTA_HOSTNAME "zmsesame"
#define DOOR_OPEN_IS_HIGH 1
// ------------------ SERIAL CONFIG --------------------//
#define PRINTDEBUG true
#define SERIALDEBUG Serial

#define DUMPS(s)                                                               \
	{ SERIALDEBUG.print(F(s)); }
#define DUMPSLN(s)                                                             \
	{ SERIALDEBUG.println(F(s)); }
#define DUMPPRINTLN()                                                          \
	{ SERIALDEBUG.println(); }
#define DUMPV(v)                                                               \
	{ SERIALDEBUG.print(v); }
#define DUMPLN(s, v)                                                           \
	{                                                                          \
		DUMPS(s);                                                              \
		DUMPV(v);                                                              \
		DUMPPRINTLN();                                                         \
	}
#define DUMP(s, v)                                                             \
	{                                                                          \
		DUMPS(s);                                                              \
		DUMPV(v);                                                              \
	}

#if defined(ESP8266)
#include <ESP8266WiFi.h>
#endif

#if defined(ESP32)
#include <WiFi.h>
#endif
