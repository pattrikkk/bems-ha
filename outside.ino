#include <WiFiManager.h>
#include <WiFiClientSecure.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <OneWire.h>
#include <DallasTemperature.h>

static const char ca_cert[] PROGMEM = R"EOF(
-----BEGIN CERTIFICATE-----
-----END CERTIFICATE-----
)EOF";

// --- Konfigurácia ---
char mqtt_server[40]  = "192.168.0.20";
char mqtt_port_str[6] = "8883";
char mqtt_user[40]    = "admin";
char mqtt_pass[40]    = "";
char mqtt_prefix[40]  = "building";
char ds_pin_str[5]    = "4";

// Témy
char topic_state[100];
char topic_avail[100];
char topic_disc_temp[100];

WiFiClientSecure espClient;
PubSubClient client(espClient);
OneWire *oneWire       = nullptr;
DallasTemperature *sensors = nullptr;

void sendDiscovery() {
  DynamicJsonDocument doc(600);
  char buffer[600];

  doc["name"]         = "Outside Temperature";
  doc["stat_t"]       = topic_state;
  doc["avty_t"]       = topic_avail;
  doc["unit_of_meas"] = "°C";
  doc["dev_cla"]      = "temperature";
  doc["stat_cla"]     = "measurement";
  doc["val_tpl"]      = "{{ value_json.temperature }}";
  doc["uniq_id"]      = "out_temp_sensor_esp32";

  JsonObject dev  = doc.createNestedObject("dev");
  dev["ids"]  = "esp32_outside_monitor";
  dev["name"] = "Outside Monitor Hub";
  dev["mf"]   = "DIY";
  dev["mdl"]  = "ESP32 + DS18B20";

  serializeJson(doc, buffer);
  client.publish(topic_disc_temp, buffer, true);
  Serial.print("Odoslaný Discovery (Temp) -> "); Serial.println(topic_disc_temp);

  client.publish(topic_avail, "online", true);
  Serial.println("MQTT Status nastavený na: online");
}

void setup() {
  Serial.begin(115200);
  delay(1000);
  Serial.println("\n--- START ESP32 OUTSIDE MONITOR ---");

  WiFiManager wm;

  pinMode(0, INPUT_PULLUP);
  if (digitalRead(0) == LOW) {
    Serial.println("Resetujem WiFiManager nastavenia...");
    wm.resetSettings();
  }

  WiFiManagerParameter custom_mqtt_server("server", "MQTT Server IP", mqtt_server,  40);
  WiFiManagerParameter custom_mqtt_port  ("port",   "MQTT Port",      mqtt_port_str, 6);
  WiFiManagerParameter custom_mqtt_user  ("user",   "MQTT User",      mqtt_user,    40);
  WiFiManagerParameter custom_mqtt_pass  ("pass",   "MQTT Password",  mqtt_pass,    40);
  WiFiManagerParameter custom_mqtt_prefix("prefix", "MQTT Prefix",    mqtt_prefix,  40);
  WiFiManagerParameter custom_ds_pin     ("dspin",  "DS18B20 Pin",    ds_pin_str,    5);

  wm.addParameter(&custom_mqtt_server);
  wm.addParameter(&custom_mqtt_port);
  wm.addParameter(&custom_mqtt_user);
  wm.addParameter(&custom_mqtt_pass);
  wm.addParameter(&custom_mqtt_prefix);
  wm.addParameter(&custom_ds_pin);

  if (!wm.autoConnect("ESP32_Outside_Setup")) {
    Serial.println("Nepodarilo sa pripojiť, reštartujem...");
    ESP.restart();
  }

  strcpy(mqtt_server,  custom_mqtt_server.getValue());
  strcpy(mqtt_port_str,custom_mqtt_port.getValue());
  strcpy(mqtt_user,    custom_mqtt_user.getValue());
  strcpy(mqtt_pass,    custom_mqtt_pass.getValue());
  strcpy(mqtt_prefix,  custom_mqtt_prefix.getValue());
  strcpy(ds_pin_str,   custom_ds_pin.getValue());

  sprintf(topic_state,     "%s/sensor/outside/state",        mqtt_prefix);
  sprintf(topic_avail,     "%s/sensor/outside/status",       mqtt_prefix);
  sprintf(topic_disc_temp, "%s/sensor/outside_temp/config",  mqtt_prefix);

  Serial.println("Konfigurácia načítaná:");
  Serial.print("MQTT Server: "); Serial.println(mqtt_server);
  Serial.print("Prefix: ");      Serial.println(mqtt_prefix);
  Serial.print("DS18B20 Pin: "); Serial.println(ds_pin_str);

  // Inicializácia DS18B20
  pinMode(atoi(ds_pin_str), INPUT_PULLUP);
  oneWire = new OneWire(atoi(ds_pin_str));
  sensors = new DallasTemperature(oneWire);
  sensors->begin();

  Serial.print("Nájdené DS18B20 senzory: ");
  Serial.println(sensors->getDeviceCount());

  espClient.setCACert(ca_cert);

  client.setServer(mqtt_server, atoi(mqtt_port_str));
  client.setBufferSize(1024);
}

void loop() {
  if (!client.connected()) {
    Serial.print("Pripájanie k MQTT...");
    if (client.connect("ESP32_Outside", mqtt_user, mqtt_pass, topic_avail, 1, true, "offline")) {
      Serial.println(" OK");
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
  if (millis() - lastMsg > 30000) {
    lastMsg = millis();

    sensors->requestTemperatures();
    float t = sensors->getTempCByIndex(0);

    if (t != DEVICE_DISCONNECTED_C) {
      StaticJsonDocument<96> dataDoc;
      dataDoc["temperature"] = serialized(String(t, 1));

      char dataBuffer[96];
      serializeJson(dataDoc, dataBuffer);

      if (client.publish(topic_state, dataBuffer)) {
        Serial.print("Odoslané dáta: ");
        Serial.println(dataBuffer);
      } else {
        Serial.println("MQTT Publish CHYBA!");
      }
    } else {
      Serial.println("CHYBA: DS18B20 neodpovedá! Skontroluj zapojenie a pull-up rezistor.");
    }
  }
}