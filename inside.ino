#include <WiFiManager.h>
#include <WiFiClientSecure.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <DHT.h>

static const char ca_cert[] PROGMEM = R"EOF(
-----BEGIN CERTIFICATE-----
-----END CERTIFICATE-----
)EOF";

// --- Konfigurácia ---
char mqtt_server[40]   = "192.168.0.20";
char mqtt_port_str[6]  = "8883";
char mqtt_user[40]     = "admin";
char mqtt_pass[40]     = "";
char mqtt_prefix[40]   = "building";
char interval_str[10]  = "30000";
char dht_pin_str[5]    = "15";

// Témy generované dynamicky
char topic_state[100];
char topic_avail[100];
char topic_cmd[100];
char topic_disc_temp[100];
char topic_disc_hum[100];
char topic_disc_btn[100];

unsigned long publishInterval = 30000;
bool forcePublish = false;

WiFiClientSecure espClient;
PubSubClient client(espClient);
DHT *dht_sensor = nullptr;

void publishSensorData() {
  float h = dht_sensor->readHumidity();
  float t = dht_sensor->readTemperature();

  if (isnan(h) || isnan(t)) {
    Serial.println("CHYBA: DHT22 neodpovedá!");
    return;
  }

  StaticJsonDocument<128> dataDoc;
  dataDoc["temperature"] = serialized(String(t, 1));
  dataDoc["humidity"]    = serialized(String(h, 1));

  char dataBuffer[128];
  serializeJson(dataDoc, dataBuffer);
  if (client.publish(topic_state, dataBuffer)) {
    Serial.print("Odoslané dáta: ");
    Serial.println(dataBuffer);
  } else {
    Serial.println("MQTT Publish CHYBA!");
  }
}

void mqttCallback(char* topic, byte* payload, unsigned int length) {
  char msg[64];
  length = min(length, (unsigned int)63);
  memcpy(msg, payload, length);
  msg[length] = '\0';

  Serial.print("Príkaz prijatý [");
  Serial.print(topic);
  Serial.print("]: ");
  Serial.println(msg);

  if (strcmp(msg, "update") == 0) {
    forcePublish = true;

  } else if (strcmp(msg, "restart") == 0) {
    Serial.println("Reštartujem ESP32...");
    delay(500);
    ESP.restart();

  } else if (strncmp(msg, "interval:", 9) == 0) {
    unsigned long newInterval = atol(msg + 9);
    if (newInterval >= 1000) {
      publishInterval = newInterval;
      Serial.print("Nový interval: ");
      Serial.print(publishInterval);
      Serial.println(" ms");
    } else {
      Serial.println("Interval musí byť aspoň 1000 ms");
    }
  }
}

void sendDiscovery() {
  DynamicJsonDocument doc(600);
  char buffer[600];

  // 1. DISCOVERY PRE TEPLOTU
  doc.clear();
  doc["name"]         = "Interior Temperature";
  doc["stat_t"]       = topic_state;
  doc["avty_t"]       = topic_avail;
  doc["unit_of_meas"] = "°C";
  doc["dev_cla"]      = "temperature";
  doc["stat_cla"]     = "measurement";
  doc["val_tpl"]      = "{{ value_json.temperature }}";
  doc["uniq_id"]      = "int_temp_sensor_esp32";

  JsonObject dev = doc.createNestedObject("dev");
  dev["ids"]  = "esp32_interior_monitor";
  dev["name"] = "Interior Monitor Hub";
  dev["mf"]   = "DIY";
  dev["mdl"]  = "ESP32 + DHT22";

  serializeJson(doc, buffer);
  client.publish(topic_disc_temp, buffer, true);
  Serial.print("Odoslaný Discovery (Temp) -> "); Serial.println(topic_disc_temp);

  // 2. DISCOVERY PRE VLHKOSŤ
  doc.clear();
  doc["name"]         = "Interior Humidity";
  doc["stat_t"]       = topic_state;
  doc["avty_t"]       = topic_avail;
  doc["unit_of_meas"] = "%";
  doc["dev_cla"]      = "humidity";
  doc["stat_cla"]     = "measurement";
  doc["val_tpl"]      = "{{ value_json.humidity }}";
  doc["uniq_id"]      = "int_hum_sensor_esp32";

  doc.createNestedObject("dev")["ids"] = "esp32_interior_monitor";

  serializeJson(doc, buffer);
  client.publish(topic_disc_hum, buffer, true);
  Serial.print("Odoslaný Discovery (Hum)  -> "); Serial.println(topic_disc_hum);

  // 3. DISCOVERY PRE TLAČIDLO "Update now"
  doc.clear();
  doc["name"]      = "Interior Update Now";
  doc["avty_t"]    = topic_avail;
  doc["cmd_t"]     = topic_cmd;
  doc["payload_press"] = "update";
  doc["uniq_id"]   = "int_btn_update_esp32";

  doc.createNestedObject("dev")["ids"] = "esp32_interior_monitor";

  serializeJson(doc, buffer);
  client.publish(topic_disc_btn, buffer, true);
  Serial.print("Odoslaný Discovery (Btn)  -> "); Serial.println(topic_disc_btn);

  // 4. STATUS ONLINE
  client.publish(topic_avail, "online", true);
  Serial.println("MQTT Status nastavený na: online");
}

void setup() {
  Serial.begin(115200);
  delay(1000);
  Serial.println("\n--- START ESP32 INTERIOR MONITOR ---");

  WiFiManager wm;

  pinMode(0, INPUT_PULLUP);
  if (digitalRead(0) == LOW) {
    Serial.println("Resetujem WiFiManager nastavenia...");
    wm.resetSettings();
  }

  WiFiManagerParameter custom_mqtt_server  ("server",   "MQTT Server IP",  mqtt_server,  40);
  WiFiManagerParameter custom_mqtt_port    ("port",     "MQTT Port",       mqtt_port_str, 6);
  WiFiManagerParameter custom_mqtt_user    ("user",     "MQTT User",       mqtt_user,    40);
  WiFiManagerParameter custom_mqtt_pass    ("pass",     "MQTT Password",   mqtt_pass,    40);
  WiFiManagerParameter custom_mqtt_prefix  ("prefix",   "MQTT Prefix",     mqtt_prefix,  40);
  WiFiManagerParameter custom_interval     ("interval", "Interval (ms)",   interval_str, 10);
  WiFiManagerParameter custom_dht_pin      ("dhtpin",   "DHT Pin",         dht_pin_str,   5);

  wm.addParameter(&custom_mqtt_server);
  wm.addParameter(&custom_mqtt_port);
  wm.addParameter(&custom_mqtt_user);
  wm.addParameter(&custom_mqtt_pass);
  wm.addParameter(&custom_mqtt_prefix);
  wm.addParameter(&custom_interval);
  wm.addParameter(&custom_dht_pin);

  if (!wm.autoConnect("ESP32_Interior_Setup")) {
    Serial.println("Nepodarilo sa pripojiť, reštartujem...");
    ESP.restart();
  }

  strcpy(mqtt_server,  custom_mqtt_server.getValue());
  strcpy(mqtt_port_str,custom_mqtt_port.getValue());
  strcpy(mqtt_user,    custom_mqtt_user.getValue());
  strcpy(mqtt_pass,    custom_mqtt_pass.getValue());
  strcpy(mqtt_prefix,  custom_mqtt_prefix.getValue());
  strcpy(interval_str, custom_interval.getValue());
  strcpy(dht_pin_str,  custom_dht_pin.getValue());

  publishInterval = atol(interval_str);
  if (publishInterval < 1000) publishInterval = 30000;

  // Zloženie MQTT tém
  sprintf(topic_state,     "%s/sensor/interior/state",          mqtt_prefix);
  sprintf(topic_avail,     "%s/sensor/interior/status",         mqtt_prefix);
  sprintf(topic_cmd,       "%s/sensor/interior/cmd",            mqtt_prefix);
  sprintf(topic_disc_temp, "%s/sensor/interior_temp/config",    mqtt_prefix);
  sprintf(topic_disc_hum,  "%s/sensor/interior_hum/config",     mqtt_prefix);
  sprintf(topic_disc_btn,  "%s/button/interior_update/config",  mqtt_prefix);

  Serial.println("Konfigurácia načítaná:");
  Serial.print("MQTT Server: "); Serial.print(mqtt_server);
  Serial.print(":"); Serial.println(mqtt_port_str);
  Serial.print("User: ");        Serial.println(mqtt_user);
  Serial.print("Prefix: ");      Serial.println(mqtt_prefix);
  Serial.print("Interval: ");    Serial.print(publishInterval); Serial.println(" ms");
  Serial.print("DHT Pin: ");     Serial.println(dht_pin_str);

  // Inicializácia DHT22
  dht_sensor = new DHT(atoi(dht_pin_str), DHT22);
  dht_sensor->begin();

  espClient.setCACert(ca_cert);

  client.setServer(mqtt_server, atoi(mqtt_port_str));
  client.setBufferSize(1024);
  client.setCallback(mqttCallback);
}

void loop() {
  if (!client.connected()) {
    Serial.print("Pripájanie k MQTT...");
    if (client.connect("ESP32_Interior", mqtt_user, mqtt_pass, topic_avail, 1, true, "offline")) {
      Serial.println(" OK");
      client.subscribe(topic_cmd);
      Serial.print("Subscribed: "); Serial.println(topic_cmd);
      sendDiscovery();
    } else {
      Serial.print(" Chyba, rc=");
      Serial.print(client.state());
      Serial.println(" - skúsim o 5 sekúnd");
      delay(5000);
      return;
    }
  }

  client.loop();

  static unsigned long lastMsg = 0;
  if (forcePublish || (millis() - lastMsg > publishInterval)) {
    lastMsg = millis();
    forcePublish = false;
    publishSensorData();
  }
}