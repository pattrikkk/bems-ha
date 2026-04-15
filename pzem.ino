#include <Arduino.h>
#include <ArduinoJson.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <PubSubClient.h>
#include <MycilaPZEM.h>

static const char ca_cert[] PROGMEM = R"EOF(
-----BEGIN CERTIFICATE-----
-----END CERTIFICATE-----
)EOF";

// ---------- Wi-Fi ----------
const char* ssid     = "";
const char* password = "";

// ---------- MQTT ----------
const char* mqtt_server   = "192.168.0.20";
const uint16_t mqtt_port  = 8883;
const char* mqtt_user     = "admin";
const char* mqtt_pass     = "";
const char* mqtt_prefix   = "building";
const char* device_id     = "esp32_pzem";

WiFiClientSecure espClient;
PubSubClient client(espClient);

// ---------- PZEM Devices ----------
Mycila::PZEM pzem1; // UART1 → 0x01
Mycila::PZEM pzem2; // UART2 → 0x02
Mycila::PZEM pzem3; // UART2 → 0x03

// ---------- UART pins ----------
#define UART1_RX 16
#define UART1_TX 17
#define UART2_RX 14
#define UART2_TX 27

// ---------- Publish interval ----------
#define PUBLISH_INTERVAL_MS 30000UL

// ---------- Sensor definitions ----------
struct SensorDef {
  const char* key;
  const char* name;
  const char* unit;
  const char* device_class;
  const char* state_class;
};

static const SensorDef SENSORS[] = {
  { "voltage",       "Voltage",       "V",   "voltage",      "measurement"      },
  { "current",       "Current",       "A",   "current",      "measurement"      },
  { "active_power",  "Active Power",  "W",   "power",        "measurement"      },
  { "power_factor",  "Power Factor",  "",    "power_factor", "measurement"      },
  { "frequency",     "Frequency",     "Hz",  "frequency",    "measurement"      },
  { "active_energy", "Active Energy", "Wh",  "energy",       "total_increasing" },
};
static const int NUM_SENSORS = sizeof(SENSORS) / sizeof(SENSORS[0]);

// ---------- Topic helpers ----------
void getStateTopic(char* buf, size_t len, const char* line) {
  snprintf(buf, len, "%s/energy/%s/state", mqtt_prefix, line);
}
void getAvailTopic(char* buf, size_t len, const char* line) {
  snprintf(buf, len, "%s/energy/%s/status", mqtt_prefix, line);
}
void getDiscTopic(char* buf, size_t len, const char* line, const char* key) {
  snprintf(buf, len, "%s/sensor/%s_%s/config", mqtt_prefix, line, key);
}

// ---------- Send Discovery for one phase ----------
void sendDiscovery(const char* line, const char* line_label) {
  char state_topic[120];
  char avail_topic[120];
  char disc_topic[120];

  getStateTopic(state_topic, sizeof(state_topic), line);
  getAvailTopic(avail_topic, sizeof(avail_topic), line);

  for (int i = 0; i < NUM_SENSORS; i++) {
    const SensorDef& s = SENSORS[i];
    getDiscTopic(disc_topic, sizeof(disc_topic), line, s.key);

    DynamicJsonDocument doc(768);

    char name[80];
    snprintf(name, sizeof(name), "%s %s", line_label, s.name);
    doc["name"] = name;

    doc["stat_t"] = state_topic;
    doc["avty_t"] = avail_topic;

    char val_tpl[80];
    snprintf(val_tpl, sizeof(val_tpl), "{{ value_json.%s }}", s.key);
    doc["val_tpl"] = val_tpl;

    if (strlen(s.unit) > 0)         doc["unit_of_meas"] = s.unit;
    if (strlen(s.device_class) > 0) doc["dev_cla"]      = s.device_class;
    doc["stat_cla"] = s.state_class;

    char uniq[80];
    snprintf(uniq, sizeof(uniq), "%s_%s_%s", mqtt_prefix, line, s.key);
    doc["uniq_id"] = uniq;

    JsonObject dev = doc.createNestedObject("dev");
    dev["ids"]  = device_id;
    dev["name"] = "Building Energy Monitor";
    dev["mdl"]  = "ESP32 PZEM-004T";
    dev["mf"]   = "Espressif";

    char buffer[768];
    size_t written = serializeJson(doc, buffer, sizeof(buffer));

    Serial.print("DISC [");
    Serial.print(disc_topic);
    Serial.print("] len=");
    Serial.print(written);
    Serial.print(" : ");
    Serial.println(buffer);

    bool ok = client.publish(disc_topic, buffer, true); // retained
    if (!ok) Serial.println("  !! DISC publish FAILED (buffer too small?)");

    delay(50); // small gap so broker can process each message
  }

  // Mark this line as online
  char avail_buf[120];
  getAvailTopic(avail_buf, sizeof(avail_buf), line);
  client.publish(avail_buf, "online", true);
}

// ---------- Publish sensor state ----------
void publishState(const char* line, Mycila::PZEM& pzem) {
  char state_topic[120];
  getStateTopic(state_topic, sizeof(state_topic), line);

  // Let the library fill all fields
  StaticJsonDocument<512> full;
  pzem.toJson(full.to<JsonObject>());

  // Copy only the 6 fields we care about
  StaticJsonDocument<256> doc;
  doc["voltage"]       = full["voltage"];
  doc["current"]       = full["current"];
  doc["active_power"]  = full["active_power"];
  doc["power_factor"]  = full["power_factor"];
  doc["frequency"]     = full["frequency"];
  doc["active_energy"] = full["active_energy"];

  client.beginPublish(state_topic, measureJson(doc), false);
  serializeJson(doc, client);
  client.endPublish();

  serializeJson(doc, Serial);
  Serial.println();
}

// ---------- Wi-Fi ----------
void setupWiFi() {
  Serial.print("Connecting to Wi-Fi...");
  WiFi.begin(ssid, password);
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println(" connected!");
}

// ---------- MQTT reconnect ----------
void reconnectMQTT() {
  char lwt_topic[120];
  getAvailTopic(lwt_topic, sizeof(lwt_topic), "L1");

  while (!client.connected()) {
    Serial.print("Connecting to MQTT...");
    if (client.connect(device_id, mqtt_user, mqtt_pass, lwt_topic, 1, true, "offline")) {
      Serial.println(" connected! Sending discovery...");
      sendDiscovery("L1", "L1");
      sendDiscovery("L2", "L2");
      sendDiscovery("L3", "L3");
      Serial.println("Discovery done.");
    } else {
      Serial.print(" failed rc=");
      Serial.print(client.state());
      Serial.println(" retrying in 5s...");
      delay(5000);
    }
  }
}

// ---------- Setup ----------
void setup() {
  Serial.begin(115200);

  setupWiFi();

  espClient.setCACert(ca_cert);

  client.setServer(mqtt_server, mqtt_port);
  client.setBufferSize(1024); // must be large enough for discovery messages

  Serial1.begin(9600, SERIAL_8N1, UART1_RX, UART1_TX);
  Serial2.begin(9600, SERIAL_8N1, UART2_RX, UART2_TX);

  pzem1.begin(Serial1, UART1_RX, UART1_TX, 0x01, true);
  pzem2.begin(Serial2, UART2_RX, UART2_TX, 0x02, true);
  pzem3.begin(Serial2, UART2_RX, UART2_TX, 0x03, true);
}

// ---------- Loop ----------
void loop() {
  if (!client.connected()) {
    reconnectMQTT();
  }
  client.loop();

  static unsigned long lastPublish = 0;
  if (millis() - lastPublish >= PUBLISH_INTERVAL_MS) {
    lastPublish = millis();

    if (pzem1.isEnabled()) publishState("L1", pzem1);
    if (pzem2.isEnabled()) publishState("L2", pzem2);
    if (pzem3.isEnabled()) publishState("L3", pzem3);
  }
}