#include <WiFi.h>
#include <WebServer.h>
#include <ArduinoJson.h>

/* ================= WIFI ================= */
const char *ssid = "MUNDIATATH - KERALA VISION";
const char *password = "mundiatath8032";
WebServer server(80);

/* ================= MOTOR (L298N) ================= */
#define IN1 14
#define IN2 12
#define IN3 27
#define IN4 26

/* ================= IR EDGE ================= */
#define IR_LEFT_PIN  13
#define IR_RIGHT_PIN 32

/* ================= FLAME ================= */
#define FLAME_PIN 25      // LOW = FIRE

/* ================= GAS ================= */
#define MQ6_PIN 34
#define GAS_THRESHOLD 1500

/* ================= ULTRASONIC ================= */
#define TRIG_PIN 18
#define ECHO_PIN 19
#define SAFE_DISTANCE_CM 20

/* ================= BUZZER (PASSIVE) ================= */
#define BUZZER_PIN 4      // Passive buzzer

/* ================= STATE ================= */
String roverState = "STOPPED";

bool edgeDetected, obstacleDetected, gasDetected, fireDetected;
int distanceCM = -1;
int gasValue = 0;

/* ================= PATROL STORAGE ================= */
#define MAX_STEPS 20

struct PatrolStep {
  int action;
  unsigned long duration;
};

PatrolStep patrolPath[MAX_STEPS];
int patrolLength = 0;

bool patrolMode = false;
int patrolIndex = 0;
unsigned long patrolStartTime = 0;

/* Patrol actions */
#define ACT_FORWARD  0
#define ACT_LEFT     1
#define ACT_RIGHT    2
#define ACT_BACKWARD 3

/* ================= MOTOR CONTROL ================= */
void stopMotors() {
  digitalWrite(IN1, LOW); digitalWrite(IN2, LOW);
  digitalWrite(IN3, LOW); digitalWrite(IN4, LOW);
  roverState = "STOPPED";
}

void forward() {
  digitalWrite(IN3, HIGH); digitalWrite(IN4, LOW);
  digitalWrite(IN1, HIGH); digitalWrite(IN2, LOW);
  roverState = "FORWARD";
}

void backward() {
  digitalWrite(IN3, LOW); digitalWrite(IN4, HIGH);
  digitalWrite(IN1, LOW); digitalWrite(IN2, HIGH);
  roverState = "BACKWARD";
}

void left() {
  digitalWrite(IN3, LOW); digitalWrite(IN4, HIGH);
  digitalWrite(IN1, HIGH); digitalWrite(IN2, LOW);
  roverState = "LEFT";
}

void right() {
  digitalWrite(IN3, HIGH); digitalWrite(IN4, LOW);
  digitalWrite(IN1, LOW); digitalWrite(IN2, HIGH);
  roverState = "RIGHT";
}

/* ================= ULTRASONIC ================= */
int readUltrasonic() {
  digitalWrite(TRIG_PIN, LOW);
  delayMicroseconds(2);
  digitalWrite(TRIG_PIN, HIGH);
  delayMicroseconds(10);
  digitalWrite(TRIG_PIN, LOW);

  long duration = pulseIn(ECHO_PIN, HIGH, 25000);
  if (duration == 0) return -1;

  int d = duration * 0.034 / 2;
  if (d < 2 || d > 400) return -1;
  return d;
}

/* ================= SAFETY ================= */
void checkSafety() {
  fireDetected = (digitalRead(FLAME_PIN) == LOW);

  gasValue = analogRead(MQ6_PIN);
  gasDetected = gasValue > GAS_THRESHOLD;

  edgeDetected =
    digitalRead(IR_LEFT_PIN) == HIGH ||
    digitalRead(IR_RIGHT_PIN) == HIGH;

  distanceCM = readUltrasonic();
  obstacleDetected = (distanceCM != -1 && distanceCM <= SAFE_DISTANCE_CM);

  if (fireDetected) roverState = "FIRE";
  else if (gasDetected) roverState = "GAS";
  else if (edgeDetected) roverState = "EDGE";
  else if (obstacleDetected) roverState = "OBSTACLE";
  else if (!patrolMode) roverState = "STOPPED";
}

/* ================= PATROL ENGINE ================= */
void runPatrol() {
  if (!patrolMode) return;

  checkSafety();

  if (fireDetected || gasDetected || edgeDetected || obstacleDetected) {
    stopMotors();
    patrolMode = false;
    roverState = "PATROL_ABORTED";
    return;
  }

  if (patrolLength <= 0 || patrolIndex >= patrolLength) {
    stopMotors();
    patrolMode = false;
    roverState = "PATROL_DONE";
    return;
  }

  PatrolStep step = patrolPath[patrolIndex];

  if (millis() - patrolStartTime >= step.duration) {
    patrolIndex++;
    patrolStartTime = millis();

    if (patrolIndex >= patrolLength) {
      stopMotors();
      patrolMode = false;
      roverState = "PATROL_DONE";
      return;
    }

    step = patrolPath[patrolIndex];
  }

  switch (step.action) {
    case ACT_FORWARD:  forward(); break;
    case ACT_LEFT:     left(); break;
    case ACT_RIGHT:    right(); break;
    case ACT_BACKWARD: backward(); break;
  }
}

/* ================= CORS ================= */
void sendCORS() {
  server.sendHeader("Access-Control-Allow-Origin", "*");
}

/* ================= MANUAL MOVE ================= */
void handleMove() {
  sendCORS();
  checkSafety();

  String dir = server.arg("dir");

  if (dir == "backward") {
    backward();
    server.send(200, "application/json", "{\"state\":\"ESCAPE\"}");
    return;
  }

  if (fireDetected || gasDetected || edgeDetected || obstacleDetected) {
    stopMotors();
    server.send(403, "application/json",
      "{\"error\":\"SAFETY_ACTIVE\",\"state\":\"" + roverState + "\"}");
    return;
  }

  if      (dir == "forward") forward();
  else if (dir == "left")    left();
  else if (dir == "right")   right();
  else                       stopMotors();

  server.send(200, "application/json",
    "{\"state\":\"" + roverState + "\"}");
}

/* ================= STATUS ================= */
void handleStatus() {
  sendCORS();
  checkSafety();

  String json = "{";
  json += "\"state\":\"" + roverState + "\",";
  json += "\"distance\":" + String(distanceCM) + ",";
  json += "\"gas\":" + String(gasValue) + ",";
  json += "\"edge\":" + String(edgeDetected) + ",";
  json += "\"flame\":" + String(fireDetected);
  json += "}";

  server.send(200, "application/json", json);
}

/* ================= PATROL HTTP HANDLERS ================= */
// Expect JSON body: [ { "action": "forward", "time": 1000 }, ... ]
void handlePatrolSet() {
  sendCORS();

  if (!server.hasArg("plain")) {
    server.send(400, "application/json", "{\"error\":\"NO_BODY\"}");
    return;
  }

  String body = server.arg("plain");
  StaticJsonDocument<1024> doc;
  DeserializationError err = deserializeJson(doc, body);
  if (err) {
    server.send(400, "application/json", "{\"error\":\"BAD_JSON\"}");
    return;
  }

  if (!doc.is<JsonArray>()) {
    server.send(400, "application/json", "{\"error\":\"ARRAY_REQUIRED\"}");
    return;
  }

  JsonArray arr = doc.as<JsonArray>();

  patrolLength = 0;
  for (JsonVariant v : arr) {
    if (!v.is<JsonObject>()) continue;
    const char* act = v["action"] | "";
    unsigned long dur = v["time"] | 0;

    if (dur == 0) continue;
    if (patrolLength >= MAX_STEPS) break;

    int code = ACT_FORWARD;
    if      (strcmp(act, "forward")  == 0) code = ACT_FORWARD;
    else if (strcmp(act, "left")     == 0) code = ACT_LEFT;
    else if (strcmp(act, "right")    == 0) code = ACT_RIGHT;
    else if (strcmp(act, "backward") == 0) code = ACT_BACKWARD;

    patrolPath[patrolLength].action   = code;
    patrolPath[patrolLength].duration = dur;
    patrolLength++;
  }

  patrolMode = false;
  patrolIndex = 0;
  patrolStartTime = 0;

  String resp = "{\"steps\":" + String(patrolLength) + "}";
  server.send(200, "application/json", resp);
}

void handlePatrolStart() {
  sendCORS();

  if (patrolLength <= 0) {
    server.send(400, "application/json", "{\"error\":\"NO_STEPS\"}");
    return;
  }

  checkSafety();
  if (fireDetected || gasDetected || edgeDetected || obstacleDetected) {
    stopMotors();
    server.send(403, "application/json",
      "{\"error\":\"SAFETY_ACTIVE\",\"state\":\"" + roverState + "\"}");
    return;
  }

  patrolMode = true;
  patrolIndex = 0;
  patrolStartTime = millis();
  roverState = "PATROLLING";

  server.send(200, "application/json", "{\"state\":\"PATROL_STARTED\"}");
}

void handlePatrolStop() {
  sendCORS();

  patrolMode = false;
  stopMotors();
  roverState = "PATROL_STOPPED";

  server.send(200, "application/json", "{\"state\":\"PATROL_STOPPED\"}");
}

/* ================= SETUP ================= */
void setup() {
  Serial.begin(115200);

  pinMode(IN1, OUTPUT); pinMode(IN2, OUTPUT);
  pinMode(IN3, OUTPUT); pinMode(IN4, OUTPUT);

  pinMode(IR_LEFT_PIN, INPUT);
  pinMode(IR_RIGHT_PIN, INPUT);
  pinMode(FLAME_PIN, INPUT);

  pinMode(TRIG_PIN, OUTPUT);
  pinMode(ECHO_PIN, INPUT);

  pinMode(BUZZER_PIN, OUTPUT);
  digitalWrite(BUZZER_PIN, LOW);

  stopMotors();

  WiFi.begin(ssid, password);
  Serial.print("Connecting to WiFi");
  while (WiFi.status() != WL_CONNECTED) {
    delay(300);
    Serial.print(".");
  }
  Serial.println();
  Serial.println("WiFi connected!");
  Serial.print("ESP32 IP address: ");
  Serial.println(WiFi.localIP());

  server.on("/move", HTTP_GET, handleMove);
  server.on("/status", HTTP_GET, handleStatus);

  server.on("/patrol/set", HTTP_POST, handlePatrolSet);
  server.on("/patrol/start", HTTP_POST, handlePatrolStart);
  server.on("/patrol/stop", HTTP_POST, handlePatrolStop);

  server.begin();
  Serial.println("ROVER READY – BUZZER VIA ESP (GAS + FIRE + PATROL)");
}

/* ================= LOOP ================= */
void loop() {
  server.handleClient();
  runPatrol();

  // When not in patrol mode, still keep sensors/buzzer updated
  if (!patrolMode) {
    checkSafety();
  }

  // 🔔 Passive buzzer: square wave whenever gas or fire is active
  if (fireDetected || gasDetected) {
    digitalWrite(BUZZER_PIN, HIGH);
    delayMicroseconds(250);
    digitalWrite(BUZZER_PIN, LOW);
    delayMicroseconds(250);
  } else {
    digitalWrite(BUZZER_PIN, LOW);
    delay(5);
  }
}