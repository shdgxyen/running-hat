#include <FastLED.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <Wire.h>
#include <VL53L1X.h>
#include "secrets.h"

// --- 配置区域 ---
#define LED_PIN     D9
#define NUM_LEDS    55
#define BRIGHTNESS  80
#define LED_TYPE    WS2812B
#define COLOR_ORDER GRB

const char* ssid     = WIFI_SSID_VALUE;
const char* password = WIFI_PASSWORD_VALUE;
const char* token    = WEATHER_TOKEN_VALUE;
const char* location = "106.64693,26.618002"; // 经纬度

// --- 测距逻辑配置 ---
VL53L1X sensor;
int lastDistance = 0;
unsigned long alertStartTime = 0;
bool isAlerting = false;
const int ALERT_DURATION = 3000;    // 红色流水灯持续3秒
const int SPEED_THRESHOLD = 150;    // 接近速度阈值 (mm/50ms)
const int DISTANCE_THRESHOLD = 1500; // 仅检测1.5米以内的物体
const unsigned long WIFI_CONNECT_TIMEOUT = 10000; // WiFi 最多等待10秒

// --- 天气基础色枚举 ---
enum WeatherColor { BASE_GREEN, BASE_ORANGE, BASE_BLUE, BASE_WHITE };
WeatherColor currentBaseColor = BASE_GREEN; // 默认绿色

CRGB leds[NUM_LEDS];
unsigned long lastUpdate = 0;
const unsigned long updateInterval = 600000; // 10分钟更新一次天气
bool weatherEnabled = true;
const uint16_t WEATHER_HTTP_TIMEOUT = 200;       // 天气请求最多占用约4个测距周期
const unsigned long WEATHER_BLOCK_THRESHOLD = 200; // 超过4个测距周期就关闭天气读取

void setup() {
  Serial.begin(115200);
  pinMode(D8, OUTPUT);
  digitalWrite(D8, HIGH); // 开启风扇

  // 1. 初始化 FastLED
  FastLED.addLeds<LED_TYPE, LED_PIN, COLOR_ORDER>(leds, NUM_LEDS);
  FastLED.setBrightness(BRIGHTNESS);

  // 2. 初始化 I2C 和 传感器 (注意：如果之前你改了引脚，这里请对应修改，例如 Wire.begin(D1, D2))
  Wire.begin(D4, D5); 
  Wire.setClock(400000); 
  if (!sensor.init()) {
    Serial.println("警告: 未检测到 VL53L1X 传感器！");
  } else {
    sensor.setDistanceMode(VL53L1X::Long);
    sensor.setMeasurementTimingBudget(50000);
    sensor.startContinuous(50); // 每50ms测量一次
    Serial.println("VL53L1X 初始化成功");
  }

  // 3. WiFi 连接，超过10秒直接进入正常程序
  if (connectWiFi()) {
    // 4. 上电立刻获取一次天气，确定初始基础色
    getWeather();
    lastUpdate = millis();
  } else {
    Serial.println("使用默认绿色基础色进入正常程序。");
  }
}

void loop() {
  // 1. 优先检查激光测距
  checkTOF(); 

  // 2. 状态机渲染灯效
  if (isAlerting) {
    // 警报状态：红色快速跑马灯
    fastRedChase(); 
    if (millis() - alertStartTime > ALERT_DURATION) {
      isAlerting = false; // 3秒结束后解除警报
    }
  } else {
    // 正常状态：显示天气对应的基础色
    showBaseColor();
  }

  // 3. 定时更新天气 (保持长久运行时的准确性)
  if (weatherEnabled && millis() - lastUpdate > updateInterval) {
    getWeather();
    lastUpdate = millis();
  }
}

// --- 激光测距逻辑 ---
void checkTOF() {
  if (sensor.dataReady()) {
    int currentDistance = sensor.read();
    unsigned long now = millis();
    
    if (lastDistance > 0 && currentDistance < DISTANCE_THRESHOLD) {
      int deltaD = lastDistance - currentDistance; 
      
      // 触发警报：满足速度阈值，且当前不在警报期内
      if (deltaD > SPEED_THRESHOLD && !isAlerting) {
        Serial.print(">>> 警报！物体快速接近！速度: ");
        Serial.println(deltaD);
        startAlert();
      }
    }
    lastDistance = currentDistance;
  }
}

// --- 灯效渲染逻辑 ---

// 渲染天气基础色
void showBaseColor() {
  CRGB color;
  switch (currentBaseColor) {
    case BASE_ORANGE: color = CRGB::Orange; break; // 有雨
    case BASE_BLUE:   color = CRGB::Blue;   break; // 有雾
    case BASE_WHITE:  color = CRGB::White;  break; // 有风
    case BASE_GREEN:  color = CRGB::Green;  break; // 正常
    default:          color = CRGB::Green;  break;
  }
  fill_solid(leds, NUM_LEDS, color);
  FastLED.setBrightness(BRIGHTNESS);
  FastLED.show();
}

// 警报：红色快速流水跑马灯
void fastRedChase() {
  static uint8_t head = 0;
  fadeToBlackBy(leds, NUM_LEDS, 100); // 残影效果
  int pos = head % NUM_LEDS;
  leds[pos] = CRGB::Red;
  leds[(pos + 1) % NUM_LEDS] = CRGB::Red;
  leds[(pos + 2) % NUM_LEDS] = CRGB::Red; // 加宽跑马灯头部
  FastLED.setBrightness(255); // 警报时亮度拉满，增强提示感
  FastLED.show();
  head++;
  delay(15); 
}

// 联网时的黄色闪烁
void connectingBlink() {
  static bool state = false;
  fill_solid(leds, NUM_LEDS, state ? CRGB::Yellow : CRGB::Black);
  FastLED.show();
  state = !state;
}

bool connectWiFi() {
  Serial.print("正在连接 WiFi...");
  WiFi.begin(ssid, password);

  unsigned long connectStart = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - connectStart < WIFI_CONNECT_TIMEOUT) {
    connectingBlink(); // 黄色闪烁提示正在联网
    delay(500);
    Serial.print(".");
  }

  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("\nWiFi 已连接!");
    return true;
  }

  Serial.println("\nWiFi 10秒内未连接，跳过等待。");
  return false;
}

void startAlert() {
  isAlerting = true;
  alertStartTime = millis();
}

bool weatherRequestBlocked(unsigned long requestStart) {
  unsigned long elapsed = millis() - requestStart;
  if (elapsed <= WEATHER_BLOCK_THRESHOLD) return false;

  weatherEnabled = false;
  Serial.print("天气请求耗时 ");
  Serial.print(elapsed);
  Serial.println("ms，可能阻塞测距报警；停止后续天气读取并进入警报状态。");
  startAlert();
  return true;
}

// --- 天气数据处理逻辑 ---
void getWeather() {
  if (!weatherEnabled) return;
  if (WiFi.status() != WL_CONNECTED) return;
  
  Serial.println("正在获取最新天气数据...");
  HTTPClient http;
  String url = "http://api.caiyunapp.com/v2.5/" + String(token) + "/" + String(location) + "/realtime.json";
  
  http.begin(url);
  http.setConnectTimeout(WEATHER_HTTP_TIMEOUT);
  http.setTimeout(WEATHER_HTTP_TIMEOUT);
  unsigned long requestStart = millis();
  int httpCode = http.GET();

  if (weatherRequestBlocked(requestStart)) {
    http.end();
    return;
  }
  
  if (httpCode == 200) {
    String payload = http.getString();
    if (weatherRequestBlocked(requestStart)) {
      http.end();
      return;
    }

    StaticJsonDocument<1024> doc;
    DeserializationError error = deserializeJson(doc, payload);
    if (error) {
      Serial.println("天气 JSON 解析失败。保留上次颜色。");
      http.end();
      return;
    }
    
    String skycon = doc["result"]["realtime"]["skycon"] | "";
    Serial.print("当前天气码: ");
    Serial.println(skycon);

    // 严格按照优先级判断基础色
    if (skycon.indexOf("RAIN") != -1) {
      currentBaseColor = BASE_ORANGE;
      Serial.println("判定：有雨 -> 橙色");
    } else if (skycon.indexOf("FOG") != -1) {
      currentBaseColor = BASE_BLUE;
      Serial.println("判定：有雾 -> 蓝色");
    } else if (skycon.indexOf("WIND") != -1) {
      currentBaseColor = BASE_WHITE;
      Serial.println("判定：大风 -> 白色");
    } else {
      currentBaseColor = BASE_GREEN;
      Serial.println("判定：正常 -> 绿色");
    }
  } else {
    Serial.println("天气获取失败。保留上次颜色。");
  }
  http.end();
}
