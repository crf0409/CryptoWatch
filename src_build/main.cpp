/**
 * @file main.cpp
 * @brief M5StickCPlus2 Crypto Price Display
 * 双线程架构：数据获取线程 + 显示交互线程
 */

#include "M5StickCPlus2.h"
#include <WiFi.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <WebServer.h>
#include <Preferences.h>
#include "config.h"  // 用户配置文件

// ============== 运行时变量 ==============
// WiFi配置 (可通过网页修改)
String wifiSSID = DEFAULT_WIFI_SSID;
String wifiPassword = DEFAULT_WIFI_PASSWORD;
Preferences preferences;

// Web服务器
WebServer server(80);
bool configMode = false;

// 配置页面 HTML (gzip压缩后的base64数据会在下面定义)
// 原始HTML约500字节，gzip后约300字节
const char CONFIG_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html><html><head>
<meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>CryptoWatch Config</title>
<style>body{font-family:Arial;background:#1a1a2e;color:#fff;padding:20px;max-width:400px;margin:0 auto}
h1{color:#0ff;text-align:center}input{width:100%;padding:12px;margin:8px 0;box-sizing:border-box;border-radius:5px;border:none}
button{width:100%;padding:14px;background:#0ff;color:#000;border:none;border-radius:5px;font-size:16px;cursor:pointer;margin-top:15px}
button:hover{background:#0aa}.status{text-align:center;margin-top:20px;color:#0f0}</style></head>
<body><h1>CryptoWatch</h1><form action="/save" method="POST">
<label>WiFi SSID:</label><input type="text" name="ssid" value="%SSID%" required>
<label>WiFi Password:</label><input type="password" name="pass" value="%PASS%">
<button type="submit">Save & Restart</button></form>
<div class="status">Current: %STATUS%</div></body></html>
)rawliteral";

// 币种配置数组
const char* SYMBOLS[] = {"BTC", "ETH", "SOL", "XRP"};
const char* SYMBOLS_LOWER[] = {"btc", "eth", "sol", "xrp"};
const char* INST_IDS[] = {"BTC-USDT-SWAP", "ETH-USDT-SWAP", "SOL-USDT-SWAP", "XRP-USDT-SWAP"};

// 颜色定义
#define COLOR_BG      TFT_BLACK
#define COLOR_UP      TFT_GREEN
#define COLOR_DOWN    TFT_RED
#define COLOR_NEUTRAL TFT_WHITE
#define COLOR_WARN    TFT_YELLOW
#define COLOR_HEADER  TFT_CYAN
#define COLOR_BATTERY TFT_ORANGE

// ============== 数据结构 ==============
struct CryptoData {
    float price;
    float checkpointPrice;
    bool valid;
};

struct PolyData {
    float up;
    float down;
    bool valid;
};

// AI交易状态数据
struct AITradeData {
    char action[10];     // Hold, Up_S, Up_M, Up_L, Down_S, Down_M, Down_L, Flat
    int position;        // -3 to +3
    float nav;           // 净资产
    float pnl;           // 本局盈亏
    float positionValue; // 持仓市值（未结算的钱）
    float cash;          // 剩余现金
    int step;            // 当前步数 1-15
    int isHot;           // 是否热门信号
    // 漂移指标
    float stdChangePct;  // 波动率变化 %
    float auc;           // 对抗验证 AUC
    bool valid;
};

// ============== 共享数据 (需要互斥锁保护) ==============
SemaphoreHandle_t dataMutex;
CryptoData cryptoData[4];
PolyData polyData[4];
AITradeData aiData[4];  // AI交易状态
volatile bool dataError = false;
volatile bool dataUpdated = false;
volatile int loadingProgress = 0;  // 0-8 表示加载进度
volatile bool forceRefresh = false;  // 强制刷新标志（摇晃触发）
int lastCheckpointMinute = -1;

// ============== 显示线程专用数据 ==============
int displayMode = 0;
unsigned long lastActivityTime = 0;
bool screenOn = true;
float lastAccX = 0, lastAccY = 0, lastAccZ = 0;
unsigned long lastBtnATime = 0;
unsigned long lastBtnBTime = 0;
unsigned long lastDisplayRefresh = 0;

// ============== 线程句柄 ==============
TaskHandle_t dataTaskHandle = NULL;

// ============== 辅助函数 ==============

// 获取电池百分比 (基于锂电池电压范围 3.3V-4.2V)
int getBatteryPercent() {
    int voltage = StickCP2.Power.getBatteryVoltage();
    if (voltage >= 4200) return 100;
    if (voltage <= 3300) return 0;
    return (voltage - 3300) * 100 / 900;
}

int getCurrentCheckpoint() {
    struct tm timeinfo;
    if (!getLocalTime(&timeinfo)) return -1;
    int minute = timeinfo.tm_min;
    if (minute >= 45) return 45;
    if (minute >= 30) return 30;
    if (minute >= 15) return 15;
    return 0;
}

int getSecondsToNextCheckpoint() {
    struct tm timeinfo;
    if (!getLocalTime(&timeinfo)) return -1;

    int minute = timeinfo.tm_min;
    int second = timeinfo.tm_sec;

    int nextCheckpoint;
    if (minute >= 45) nextCheckpoint = 60;
    else if (minute >= 30) nextCheckpoint = 45;
    else if (minute >= 15) nextCheckpoint = 30;
    else nextCheckpoint = 15;

    int remainMinutes = nextCheckpoint - minute - 1;
    int remainSeconds = 60 - second;

    if (remainSeconds == 60) {
        remainSeconds = 0;
        remainMinutes++;
    }

    return remainMinutes * 60 + remainSeconds;
}

// ============== 数据获取函数 (数据线程使用) ==============

// 获取距离当前checkpoint过了多少分钟
int getMinutesSinceCheckpoint() {
    struct tm timeinfo;
    if (!getLocalTime(&timeinfo)) return -1;
    int minute = timeinfo.tm_min;
    int checkpoint;
    if (minute >= 45) checkpoint = 45;
    else if (minute >= 30) checkpoint = 30;
    else if (minute >= 15) checkpoint = 15;
    else checkpoint = 0;
    return minute - checkpoint;
}

// 获取K线数据，同时返回当前价格和checkpoint价格
float fetchCandlePrice(const char* instId, float* checkpointPrice) {
    HTTPClient http;
    http.setTimeout(HTTP_TIMEOUT);
    http.setReuse(false);
    String url = String(API_CANDLES) + instId;
    http.begin(url);

    int httpCode = http.GET();
    if (httpCode != 200) {
        http.end();
        return 0;
    }

    String payload = http.getString();
    http.end();

    JsonDocument doc;
    DeserializationError error = deserializeJson(doc, payload);
    if (error || doc["code"].as<int>() != 0) return 0;

    JsonArray data = doc["data"].as<JsonArray>();
    int size = data.size();
    if (size == 0) return 0;

    // 获取当前价格 (最后一根K线)
    JsonObject lastCandle = data[size - 1];
    float currentPrice = lastCandle["close"].as<float>();

    // 获取checkpoint价格 (从历史K线中找)
    if (checkpointPrice != nullptr) {
        int minutesAgo = getMinutesSinceCheckpoint();
        if (minutesAgo >= 0 && minutesAgo < size) {
            // 往前找 minutesAgo 根K线
            int checkpointIdx = size - 1 - minutesAgo;
            if (checkpointIdx >= 0) {
                JsonObject checkpointCandle = data[checkpointIdx];
                *checkpointPrice = checkpointCandle["close"].as<float>();
            }
        }
    }

    return currentPrice;
}

bool fetchPolyPrice(int idx, float& up, float& down) {
    HTTPClient http;
    http.setTimeout(HTTP_TIMEOUT);
    http.setReuse(false);
    String url = String(API_POLY) + SYMBOLS_LOWER[idx] + "/mid";
    http.begin(url);

    int httpCode = http.GET();
    if (httpCode != 200) {
        http.end();
        return false;
    }

    String payload = http.getString();
    http.end();

    JsonDocument doc;
    DeserializationError error = deserializeJson(doc, payload);
    if (error || doc["code"].as<int>() != 0) return false;

    up = doc["mid_price_up"].as<float>() * 100;
    down = doc["mid_price_down"].as<float>() * 100;
    return true;
}

// 获取AI交易状态
bool fetchAIStatus() {
    HTTPClient http;
    http.setTimeout(HTTP_TIMEOUT);
    http.begin(API_AI_STATUS);
    http.addHeader("Authorization", API_AI_AUTH);

    int httpCode = http.GET();
    if (httpCode != 200) {
        http.end();
        return false;
    }

    String payload = http.getString();
    http.end();

    JsonDocument doc;
    DeserializationError error = deserializeJson(doc, payload);
    if (error) return false;

    JsonArray statusArray = doc["status"].as<JsonArray>();
    if (statusArray.isNull()) return false;

    // 遍历状态数组，匹配币种
    for (JsonObject item : statusArray) {
        const char* coin = item["coin"];
        if (!coin) continue;

        int idx = -1;
        for (int i = 0; i < 4; i++) {
            if (strcmp(coin, SYMBOLS[i]) == 0) {
                idx = i;
                break;
            }
        }
        if (idx < 0) continue;

        // 更新AI数据
        const char* action = item["action"] | "Hold";
        strncpy(aiData[idx].action, action, sizeof(aiData[idx].action) - 1);
        aiData[idx].action[sizeof(aiData[idx].action) - 1] = '\0';

        aiData[idx].position = item["position"] | 0;
        aiData[idx].nav = item["nav"] | 0.0f;
        aiData[idx].pnl = item["pnl"] | 0.0f;
        aiData[idx].positionValue = item["position_value"] | 0.0f;
        aiData[idx].cash = item["cash"] | 0.0f;
        aiData[idx].step = item["step"] | 0;
        aiData[idx].isHot = item["is_hot"] | 0;
        aiData[idx].valid = true;
    }

    // 解析漂移指标 drift_summary.coins
    JsonObject driftCoins = doc["drift_summary"]["coins"];
    if (!driftCoins.isNull()) {
        for (int i = 0; i < 4; i++) {
            JsonObject coinDrift = driftCoins[SYMBOLS[i]];
            if (!coinDrift.isNull()) {
                aiData[i].stdChangePct = coinDrift["std_change_pct"] | 0.0f;
                aiData[i].auc = coinDrift["auc"] | 0.0f;
            }
        }
    }

    return true;
}

// ============== 数据获取线程 (Core 0) ==============
void dataTask(void* parameter) {
    // 等待WiFi连接稳定
    vTaskDelay(pdMS_TO_TICKS(500));

    while (true) {
        bool hasError = true;
        bool isFirstLoad = (loadingProgress < 8);

        // 获取K线数据
        for (int i = 0; i < 4; i++) {
            float checkpointPriceFromHistory = 0;
            float price = fetchCandlePrice(INST_IDS[i], &checkpointPriceFromHistory);
            if (price > 0) {
                if (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(100)) == pdTRUE) {
                    cryptoData[i].price = price;
                    cryptoData[i].valid = true;
                    if (cryptoData[i].checkpointPrice == 0 && checkpointPriceFromHistory > 0) {
                        cryptoData[i].checkpointPrice = checkpointPriceFromHistory;
                    }
                    xSemaphoreGive(dataMutex);
                }
                hasError = false;
            }
            if (isFirstLoad) loadingProgress = i + 1;
            vTaskDelay(pdMS_TO_TICKS(50));
        }

        // 获取Polymarket数据
        for (int i = 0; i < 4; i++) {
            float up, down;
            if (fetchPolyPrice(i, up, down)) {
                if (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(100)) == pdTRUE) {
                    polyData[i].up = up;
                    polyData[i].down = down;
                    polyData[i].valid = true;
                    xSemaphoreGive(dataMutex);
                }
                hasError = false;
            }
            // 更新加载进度 (Poly: 5-8)
            if (isFirstLoad) loadingProgress = 4 + i + 1;
            vTaskDelay(pdMS_TO_TICKS(50));
        }

        // 获取AI交易状态
        if (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(100)) == pdTRUE) {
            fetchAIStatus();
            xSemaphoreGive(dataMutex);
        }

        // 更新基准点价格
        int currentCheckpoint = getCurrentCheckpoint();
        if (currentCheckpoint >= 0 && currentCheckpoint != lastCheckpointMinute) {
            if (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(100)) == pdTRUE) {
                for (int i = 0; i < 4; i++) {
                    if (cryptoData[i].valid && cryptoData[i].price > 0) {
                        cryptoData[i].checkpointPrice = cryptoData[i].price;
                    }
                }
                lastCheckpointMinute = currentCheckpoint;
                xSemaphoreGive(dataMutex);
            }
        }

        // 更新状态标志
        dataError = hasError;
        dataUpdated = true;

        // 等待下次刷新（分段等待，检查强制刷新标志）
        for (int i = 0; i < DATA_FETCH_INTERVAL / 100; i++) {
            if (forceRefresh) {
                forceRefresh = false;
                break;  // 立即开始下一轮获取
            }
            vTaskDelay(pdMS_TO_TICKS(100));
        }
    }
}

// ============== 显示函数 (显示线程使用) ==============

uint16_t getPriceColor(int idx) {
    if (!cryptoData[idx].valid) return COLOR_NEUTRAL;
    if (cryptoData[idx].checkpointPrice == 0) return COLOR_NEUTRAL;

    float diff = cryptoData[idx].price - cryptoData[idx].checkpointPrice;
    if (diff > 0) return COLOR_UP;
    if (diff < 0) return COLOR_DOWN;
    return COLOR_NEUTRAL;
}

void printPrice(float price) {
    if (price > 10000) {
        StickCP2.Display.printf("%.0f", price);
    } else if (price > 100) {
        StickCP2.Display.printf("%.1f", price);
    } else if (price > 1) {
        StickCP2.Display.printf("%.2f", price);
    } else {
        StickCP2.Display.printf("%.4f", price);
    }
}

void drawCryptoRow(int y, int idx) {
    int x = 5;
    uint16_t color = getPriceColor(idx);

    StickCP2.Display.setTextColor(color);
    StickCP2.Display.setCursor(x, y);
    StickCP2.Display.print(SYMBOLS[idx]);

    if (!cryptoData[idx].valid) {
        StickCP2.Display.setTextColor(COLOR_WARN);
        StickCP2.Display.setCursor(x + 50, y);
        StickCP2.Display.print("--");
        return;
    }

    StickCP2.Display.setCursor(x + 50, y);
    printPrice(cryptoData[idx].price);

    // 显示价格变化
    if (cryptoData[idx].checkpointPrice > 0) {
        float diff = cryptoData[idx].price - cryptoData[idx].checkpointPrice;
        StickCP2.Display.setCursor(x + 140, y);
        StickCP2.Display.setTextColor(color);
        if (diff >= 0) StickCP2.Display.print("+");
        if (abs(diff) > 100) {
            StickCP2.Display.printf("%.0f", diff);
        } else if (abs(diff) > 1) {
            StickCP2.Display.printf("%.1f", diff);
        } else {
            StickCP2.Display.printf("%.3f", diff);
        }
    }
}

void drawSingleCoin(int idx) {
    StickCP2.Display.fillScreen(COLOR_BG);
    uint16_t color = getPriceColor(idx);

    // 第一行：币种名称 + 箭头 + 时间 + 电量
    StickCP2.Display.setTextSize(3);
    StickCP2.Display.setTextColor(color);
    StickCP2.Display.setCursor(5, 5);
    StickCP2.Display.print(SYMBOLS[idx]);

    // 涨跌箭头
    StickCP2.Display.setCursor(65, 5);
    if (color == COLOR_UP) StickCP2.Display.print("^");
    else if (color == COLOR_DOWN) StickCP2.Display.print("v");
    else StickCP2.Display.print("-");

    // 右上角：电量
    int batPct = getBatteryPercent();
    StickCP2.Display.setTextSize(2);
    if (batPct <= 20) {
        StickCP2.Display.setTextColor(COLOR_DOWN);
    } else if (batPct <= 50) {
        StickCP2.Display.setTextColor(COLOR_WARN);
    } else {
        StickCP2.Display.setTextColor(COLOR_UP);
    }
    StickCP2.Display.setCursor(195, 8);
    StickCP2.Display.printf("%d%%", batPct);

    // 显示时间
    struct tm timeinfo;
    if (getLocalTime(&timeinfo)) {
        StickCP2.Display.setTextSize(2);
        StickCP2.Display.setTextColor(COLOR_HEADER);
        StickCP2.Display.setCursor(85, 8);
        StickCP2.Display.printf("%02d:%02d:%02d",
            timeinfo.tm_hour, timeinfo.tm_min, timeinfo.tm_sec);
    }

    if (!cryptoData[idx].valid) {
        StickCP2.Display.setTextSize(3);
        StickCP2.Display.setTextColor(COLOR_WARN);
        StickCP2.Display.setCursor(60, 60);
        StickCP2.Display.print("NO DATA");
        return;
    }

    // 第二行：价格
    StickCP2.Display.setTextSize(3);
    StickCP2.Display.setTextColor(COLOR_NEUTRAL);
    StickCP2.Display.setCursor(5, 35);
    StickCP2.Display.print("$");
    printPrice(cryptoData[idx].price);

    // 价格行右边：漂移指标 (左右排布)
    if (aiData[idx].valid) {
        StickCP2.Display.setTextSize(2);
        // 波动率变化 (危险>50%)
        if (abs(aiData[idx].stdChangePct) > 50) {
            StickCP2.Display.setTextColor(COLOR_DOWN);
        } else {
            StickCP2.Display.setTextColor(COLOR_HEADER);
        }
        StickCP2.Display.setCursor(135, 40);
        StickCP2.Display.printf("V%.0f", aiData[idx].stdChangePct);

        // AUC (危险>0.8)
        if (aiData[idx].auc > 0.8) {
            StickCP2.Display.setTextColor(COLOR_DOWN);
        } else {
            StickCP2.Display.setTextColor(COLOR_HEADER);
        }
        StickCP2.Display.setCursor(185, 40);
        StickCP2.Display.printf("A%.1f", aiData[idx].auc);
    }

    // 第三行：价格变化
    if (cryptoData[idx].checkpointPrice > 0) {
        float diff = cryptoData[idx].price - cryptoData[idx].checkpointPrice;
        StickCP2.Display.setTextSize(2);
        StickCP2.Display.setTextColor(color);
        StickCP2.Display.setCursor(5, 62);
        if (diff >= 0) StickCP2.Display.print("+");
        if (abs(diff) > 100) {
            StickCP2.Display.printf("%.0f", diff);
        } else if (abs(diff) > 1) {
            StickCP2.Display.printf("%.2f", diff);
        } else {
            StickCP2.Display.printf("%.4f", diff);
        }
        float pct = (diff / cryptoData[idx].checkpointPrice) * 100;
        StickCP2.Display.printf(" (%.2f%%)", pct);
    }

    // 第四行：AI交易状态
    if (aiData[idx].valid) {
        StickCP2.Display.setTextSize(2);
        StickCP2.Display.setCursor(5, 87);

        // 根据仓位显示颜色
        uint16_t posColor;
        if (aiData[idx].position > 0) {
            posColor = COLOR_UP;
        } else if (aiData[idx].position < 0) {
            posColor = COLOR_DOWN;
        } else {
            posColor = COLOR_NEUTRAL;
        }

        // 显示动作
        StickCP2.Display.setTextColor(posColor);
        StickCP2.Display.printf("%s", aiData[idx].action);

        // 显示PnL
        if (aiData[idx].pnl >= 0) {
            StickCP2.Display.setTextColor(COLOR_UP);
        } else {
            StickCP2.Display.setTextColor(COLOR_DOWN);
        }
        StickCP2.Display.printf(" %+.1f", aiData[idx].pnl);

        // 右侧显示NAV和持仓市值
        StickCP2.Display.setTextSize(2);
        StickCP2.Display.setCursor(170, 83);
        StickCP2.Display.setTextColor(COLOR_NEUTRAL);
        StickCP2.Display.printf("%.0f", aiData[idx].nav);
        StickCP2.Display.setTextColor(COLOR_WARN);
        StickCP2.Display.printf("/%.0f", aiData[idx].positionValue);
    }

    // 第五行：PM概率 + Step
    StickCP2.Display.setTextSize(2);
    StickCP2.Display.setCursor(5, 110);
    if (polyData[idx].valid) {
        StickCP2.Display.setTextColor(COLOR_UP);
        StickCP2.Display.printf("%.0f", polyData[idx].up);
        StickCP2.Display.setTextColor(COLOR_NEUTRAL);
        StickCP2.Display.print("/");
        StickCP2.Display.setTextColor(COLOR_DOWN);
        StickCP2.Display.printf("%.0f", polyData[idx].down);
    }
    if (aiData[idx].valid) {
        StickCP2.Display.setTextColor(COLOR_HEADER);
        StickCP2.Display.printf(" S%d", aiData[idx].step);
    }

    // 倒计时 (右下角)
    int remainSec = getSecondsToNextCheckpoint();
    if (remainSec >= 0) {
        int mins = remainSec / 60;
        int secs = remainSec % 60;
        StickCP2.Display.setTextSize(2);
        StickCP2.Display.setTextColor(COLOR_WARN);
        StickCP2.Display.setCursor(160, 110);
        StickCP2.Display.printf("-%02d:%02d", mins, secs);
    }
}

void drawOverview() {
    StickCP2.Display.fillScreen(COLOR_BG);
    StickCP2.Display.setTextSize(2);

    // 标题
    StickCP2.Display.setTextColor(COLOR_HEADER);
    StickCP2.Display.setCursor(60, 2);
    StickCP2.Display.print("CRYPTO");
    if (dataError) {
        StickCP2.Display.setTextColor(COLOR_WARN);
        StickCP2.Display.print(" !");
    }

    // 电量显示 (右上角)
    int batPct = getBatteryPercent();
    StickCP2.Display.setTextSize(2);
    if (batPct <= 20) {
        StickCP2.Display.setTextColor(COLOR_DOWN);  // 低电量红色
    } else if (batPct <= 50) {
        StickCP2.Display.setTextColor(COLOR_WARN);  // 中等电量黄色
    } else {
        StickCP2.Display.setTextColor(COLOR_UP);    // 高电量绿色
    }
    StickCP2.Display.setCursor(180, 2);
    StickCP2.Display.printf("%d%%", batPct);

    // 分隔线
    StickCP2.Display.drawLine(0, 18, 240, 18, TFT_DARKGREY);

    // 四个币种
    int startY = 22;
    int rowH = 22;
    for (int i = 0; i < 4; i++) {
        drawCryptoRow(startY + i * rowH, i);
    }

    // 分隔线
    int bottomY = startY + 4 * rowH;
    StickCP2.Display.drawLine(0, bottomY - 3, 240, bottomY - 3, TFT_DARKGREY);

    // 时间和倒计时
    StickCP2.Display.setTextSize(2);
    struct tm timeinfo;
    if (getLocalTime(&timeinfo)) {
        StickCP2.Display.setTextColor(TFT_DARKGREY);
        StickCP2.Display.setCursor(5, bottomY);
        StickCP2.Display.printf("%02d:%02d:%02d",
            timeinfo.tm_hour, timeinfo.tm_min, timeinfo.tm_sec);

        int remainSec = getSecondsToNextCheckpoint();
        if (remainSec >= 0) {
            int mins = remainSec / 60;
            int secs = remainSec % 60;
            StickCP2.Display.setTextColor(COLOR_WARN);
            StickCP2.Display.setCursor(145, bottomY);
            StickCP2.Display.printf("-%02d:%02d", mins, secs);
        }
    }
}

void drawDisplay() {
    // 尝试获取互斥锁，超时也继续绘制
    bool gotMutex = (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(100)) == pdTRUE);

    if (displayMode == 0) {
        drawOverview();
    } else {
        drawSingleCoin(displayMode - 1);
    }

    if (gotMutex) {
        xSemaphoreGive(dataMutex);
    }
}

// ============== 电源管理 ==============

// 设置CPU频率 (单位: MHz)
void setCpuFrequency(int freqMHz) {
    setCpuFrequencyMhz(freqMHz);
}

void wakeUpScreen() {
    if (!screenOn) {
        screenOn = true;

        // 恢复CPU频率
        setCpuFrequency(CPU_FREQ_NORMAL);

        // 恢复数据线程
        if (dataTaskHandle != NULL) {
            vTaskResume(dataTaskHandle);
        }

        StickCP2.Display.wakeup();
        StickCP2.Display.setBrightness(SCREEN_BRIGHTNESS);
        drawDisplay();
    }
    lastActivityTime = millis();
}

void enterSleepMode() {
    if (screenOn) {
        screenOn = false;

        // 关闭屏幕
        StickCP2.Display.setBrightness(0);
        StickCP2.Display.sleep();

        // 暂停数据线程 (停止网络请求，但WiFi保持连接)
        if (dataTaskHandle != NULL) {
            vTaskSuspend(dataTaskHandle);
        }

        // 降低CPU频率省电
        setCpuFrequency(CPU_FREQ_LOW);
    }
}

// 检查屏幕是否面向人脸 (抬腕姿势)
// M5StickC Plus2 佩戴在手腕时，抬腕看表时屏幕朝上
bool isScreenFacingUser() {
    auto imu = StickCP2.Imu.getImuData();
    // 当设备屏幕朝向人脸时 (类似看表姿势):
    // - Z轴加速度应该接近 -1g (屏幕朝上)
    // - 或者 Y轴加速度接近 -1g (屏幕正对人脸)
    // 允许一定的角度容差
    float z = imu.accel.z;
    float y = imu.accel.y;

    // 屏幕朝上 (Z轴向下，值约-0.5到-1.0)
    bool facingUp = (z < -0.4);
    // 或者屏幕正对人脸 (手腕抬起更高)
    bool facingFront = (y < -0.6 && z < 0.3);

    return facingUp || facingFront;
}

// 返回值: 0=无活动, 1=普通活动(唤醒), 2=剧烈摇晃(刷新数据)
int checkIMUActivity() {
    StickCP2.Imu.update();
    auto imu = StickCP2.Imu.getImuData();

    float diffX = abs(imu.accel.x - lastAccX);
    float diffY = abs(imu.accel.y - lastAccY);
    float diffZ = abs(imu.accel.z - lastAccZ);
    float totalDiff = diffX + diffY + diffZ;

    lastAccX = imu.accel.x;
    lastAccY = imu.accel.y;
    lastAccZ = imu.accel.z;

    // 剧烈摇晃 - 直接唤醒并刷新数据
    if (totalDiff > IMU_SHAKE_THRESHOLD) return 2;

    // 普通活动 - 只有在屏幕面向用户时才唤醒
    if (totalDiff > IMU_THRESHOLD) {
        if (screenOn || isScreenFacingUser()) {
            return 1;  // 屏幕已开启或面向用户，允许唤醒
        }
    }

    // 屏幕关闭时，检查是否抬腕 (即使没有明显移动)
    if (!screenOn && isScreenFacingUser() && totalDiff > 0.1) {
        return 1;  // 轻微移动+正确姿势 = 唤醒
    }

    return 0;
}

// ============== WiFi配置存储 ==============

void loadWiFiConfig() {
    preferences.begin("wifi", true);
    wifiSSID = preferences.getString("ssid", "YL");
    wifiPassword = preferences.getString("pass", "YL666666");
    preferences.end();
}

void saveWiFiConfig() {
    preferences.begin("wifi", false);
    preferences.putString("ssid", wifiSSID);
    preferences.putString("pass", wifiPassword);
    preferences.end();
}

// ============== Web服务器处理 ==============

void handleRoot() {
    String html = CONFIG_HTML;
    html.replace("%SSID%", wifiSSID);
    html.replace("%PASS%", "");
    html.replace("%STATUS%", WiFi.status() == WL_CONNECTED ? "Connected" : "Not Connected");
    server.send(200, "text/html", html);
}

void handleSave() {
    if (server.hasArg("ssid") && server.hasArg("pass")) {
        wifiSSID = server.arg("ssid");
        wifiPassword = server.arg("pass");
        saveWiFiConfig();

        server.send(200, "text/html",
            "<html><body style='background:#1a1a2e;color:#fff;text-align:center;padding:50px'>"
            "<h1 style='color:#0f0'>Saved!</h1><p>Restarting...</p></body></html>");
        delay(1000);
        ESP.restart();
    } else {
        server.send(400, "text/plain", "Missing parameters");
    }
}

void startConfigMode() {
    configMode = true;

    // 停止数据任务
    if (dataTaskHandle != NULL) {
        vTaskDelete(dataTaskHandle);
        dataTaskHandle = NULL;
    }

    // 断开WiFi
    WiFi.disconnect();
    delay(100);

    // 启动AP
    WiFi.mode(WIFI_AP);
    WiFi.softAP(AP_SSID, AP_PASS);

    // 配置Web服务器
    server.on("/", handleRoot);
    server.on("/save", HTTP_POST, handleSave);
    server.begin();

    // 显示配置信息
    StickCP2.Display.fillScreen(COLOR_BG);
    StickCP2.Display.setTextSize(2);
    StickCP2.Display.setTextColor(COLOR_HEADER);
    StickCP2.Display.setCursor(30, 5);
    StickCP2.Display.print("Config Mode");

    StickCP2.Display.setTextSize(2);
    StickCP2.Display.setTextColor(COLOR_NEUTRAL);
    StickCP2.Display.setCursor(5, 30);
    StickCP2.Display.print("WiFi:");
    StickCP2.Display.print(AP_SSID);
    StickCP2.Display.setCursor(5, 52);
    StickCP2.Display.print("Pass:");
    StickCP2.Display.print(AP_PASS);
    StickCP2.Display.setCursor(5, 74);
    StickCP2.Display.print("IP:");
    StickCP2.Display.print(WiFi.softAPIP().toString());

    StickCP2.Display.setTextColor(COLOR_WARN);
    StickCP2.Display.setCursor(5, 100);
    StickCP2.Display.print("Hold B 3s to exit");
}

void configModeLoop() {
    server.handleClient();

    StickCP2.update();

    // 长按B键3秒退出配置模式
    static unsigned long exitBtnStart = 0;
    static bool exitTriggered = false;

    if (StickCP2.BtnB.isPressed()) {
        if (exitBtnStart == 0) {
            exitBtnStart = millis();
            exitTriggered = false;
        }

        unsigned long held = millis() - exitBtnStart;

        // 显示进度
        if (held >= 500 && !exitTriggered) {
            int progress = min((int)((held - 500) * 200 / 2500), 200);
            StickCP2.Display.fillRect(10, 115, 220, 20, COLOR_BG);
            StickCP2.Display.drawRect(20, 118, 200, 10, COLOR_WARN);
            StickCP2.Display.fillRect(22, 120, progress - 4, 6, COLOR_HEADER);
        }

        // 3秒后退出
        if (held >= 3000 && !exitTriggered) {
            exitTriggered = true;
            ESP.restart();
        }
    } else {
        if (exitBtnStart > 0 && !exitTriggered) {
            // 松开时清除进度
            StickCP2.Display.fillRect(10, 115, 220, 20, COLOR_BG);
        }
        exitBtnStart = 0;
        exitTriggered = false;
    }

    delay(10);
}

// ============== 初始化 ==============

void initDisplay() {
    StickCP2.Display.setRotation(1);
    StickCP2.Display.fillScreen(COLOR_BG);
    StickCP2.Display.setTextDatum(TL_DATUM);
}

void showConnecting() {
    StickCP2.Display.fillScreen(COLOR_BG);

    // 右上角显示电量
    int batPct = getBatteryPercent();
    StickCP2.Display.setTextSize(2);
    if (batPct <= 20) {
        StickCP2.Display.setTextColor(COLOR_DOWN);
    } else if (batPct <= 50) {
        StickCP2.Display.setTextColor(COLOR_WARN);
    } else {
        StickCP2.Display.setTextColor(COLOR_UP);
    }
    StickCP2.Display.setCursor(180, 5);
    StickCP2.Display.printf("%d%%", batPct);

    StickCP2.Display.setTextSize(2);
    StickCP2.Display.setTextColor(COLOR_HEADER);
    StickCP2.Display.setCursor(10, 50);
    StickCP2.Display.println("Connecting WiFi...");
}

void showError(const char* msg) {
    StickCP2.Display.fillScreen(COLOR_BG);

    // 右上角显示电量
    int batPct = getBatteryPercent();
    StickCP2.Display.setTextSize(2);
    if (batPct <= 20) {
        StickCP2.Display.setTextColor(COLOR_DOWN);
    } else if (batPct <= 50) {
        StickCP2.Display.setTextColor(COLOR_WARN);
    } else {
        StickCP2.Display.setTextColor(COLOR_UP);
    }
    StickCP2.Display.setCursor(180, 5);
    StickCP2.Display.printf("%d%%", batPct);

    StickCP2.Display.setTextSize(2);
    StickCP2.Display.setTextColor(COLOR_DOWN);
    StickCP2.Display.setCursor(10, 50);
    StickCP2.Display.println(msg);
}

bool connectWiFi() {
    showConnecting();
    WiFi.mode(WIFI_STA);
    WiFi.begin(wifiSSID.c_str(), wifiPassword.c_str());

    int attempts = 0;
    while (WiFi.status() != WL_CONNECTED && attempts < 20) {
        delay(500);
        StickCP2.Display.print(".");
        attempts++;
    }

    // 如果失败，尝试默认WiFi
    if (WiFi.status() != WL_CONNECTED) {
        WiFi.disconnect();
        delay(100);
        StickCP2.Display.println();
        StickCP2.Display.print("Try YL");
        WiFi.begin("YL", "YL666666");
        attempts = 0;
        while (WiFi.status() != WL_CONNECTED && attempts < 20) {
            delay(500);
            StickCP2.Display.print(".");
            attempts++;
        }
    }

    return WiFi.status() == WL_CONNECTED;
}

void setup() {
    auto cfg = M5.config();
    cfg.internal_spk = false;
    cfg.internal_mic = false;
    cfg.led_brightness = 0;
    StickCP2.begin(cfg);
    initDisplay();

    // 加载WiFi配置
    loadWiFiConfig();

    if (!connectWiFi()) {
        showError("WiFi Failed!");
        delay(2000);
        startConfigMode();
        return;
    }

    // 设置时区
    configTime(8 * 3600, 0, "pool.ntp.org");

    // 初始化IMU
    StickCP2.Imu.begin();
    StickCP2.Imu.update();
    auto imu = StickCP2.Imu.getImuData();
    lastAccX = imu.accel.x;
    lastAccY = imu.accel.y;
    lastAccZ = imu.accel.z;

    // 初始化数据
    for (int i = 0; i < 4; i++) {
        cryptoData[i].valid = false;
        cryptoData[i].price = 0;
        cryptoData[i].checkpointPrice = 0;
        polyData[i].valid = false;
        polyData[i].up = 0;
        polyData[i].down = 0;
        aiData[i].valid = false;
        aiData[i].position = 0;
        aiData[i].pnl = 0;
        strcpy(aiData[i].action, "Hold");
    }

    // 创建互斥锁
    dataMutex = xSemaphoreCreateMutex();

    // 创建数据获取线程 (Core 0, 优先级1)
    xTaskCreatePinnedToCore(
        dataTask,
        "DataTask",
        8192,
        NULL,
        1,
        &dataTaskHandle,
        0
    );

    lastActivityTime = millis();
    lastDisplayRefresh = millis();

    // 显示加载界面
    StickCP2.Display.fillScreen(COLOR_BG);

    // 右上角显示电量
    int batPct = getBatteryPercent();
    StickCP2.Display.setTextSize(2);
    if (batPct <= 20) {
        StickCP2.Display.setTextColor(COLOR_DOWN);
    } else if (batPct <= 50) {
        StickCP2.Display.setTextColor(COLOR_WARN);
    } else {
        StickCP2.Display.setTextColor(COLOR_UP);
    }
    StickCP2.Display.setCursor(180, 5);
    StickCP2.Display.printf("%d%%", batPct);

    // 标题
    StickCP2.Display.setTextSize(2);
    StickCP2.Display.setTextColor(COLOR_HEADER);
    StickCP2.Display.setCursor(60, 35);
    StickCP2.Display.print("Loading");

    // 进度条框架
    StickCP2.Display.drawRect(20, 65, 200, 20, COLOR_HEADER);

    // 进度文字
    StickCP2.Display.setTextSize(1);
    StickCP2.Display.setTextColor(TFT_DARKGREY);
    StickCP2.Display.setCursor(70, 95);
    StickCP2.Display.print("Fetching data...");
}

// ============== 主循环 (显示线程, Core 1) ==============
// 长按B键检测
static unsigned long btnBPressStart = 0;
static bool btnBLongTriggered = false;
static bool btnBShowingProgress = false;
static int btnBLastProgress = -1;

// 加载进度条相关
static int lastDrawnProgress = -1;

void loop() {
    // 配置模式单独处理
    if (configMode) {
        configModeLoop();
        return;
    }

    // 跳过loading，直接显示主界面
    if (lastDrawnProgress < 8) {
        lastDrawnProgress = 8;
        loadingProgress = 8;
        drawDisplay();
    }

    StickCP2.update();

    // 按钮唤醒: 点击A或B按钮唤醒屏幕
    if (!screenOn && (StickCP2.BtnA.wasPressed() || StickCP2.BtnB.wasPressed())) {
        wakeUpScreen();
        return;  // 本次循环只唤醒，不处理其他操作
    }

    // 检测活动: 0=无, 1=普通(唤醒), 2=剧烈摇晃(刷新数据)
    int imuActivity = checkIMUActivity();
    if (imuActivity >= 1) {
        wakeUpScreen();
    }
    if (imuActivity == 2) {
        // 剧烈摇晃 - 触发数据刷新
        forceRefresh = true;
    }

    // 省电模式检查
    if (screenOn && (millis() - lastActivityTime >= SLEEP_TIMEOUT)) {
        enterSleepMode();
    }

    // ===== 按钮A处理: 切换标签卡 =====
    if (StickCP2.BtnA.wasPressed()) {
        wakeUpScreen();
        if (screenOn) {
            displayMode++;
            if (displayMode > 4) displayMode = 1;
            drawDisplay();
        }
    }

    // ===== 按钮B处理: 短按返回主页，长按3秒进配置 =====
    if (StickCP2.BtnB.isPressed()) {
        if (btnBPressStart == 0) {
            btnBPressStart = millis();
            btnBLongTriggered = false;
            btnBShowingProgress = false;
            btnBLastProgress = -1;
            wakeUpScreen();
        }

        unsigned long held = millis() - btnBPressStart;

        // 长按1秒后显示提示
        if (held >= 1000 && held < 3000 && screenOn && !btnBLongTriggered) {
            int progress = (held - 1000) * 180 / 2000;

            // 第一次进入长按状态，绘制框架（只绘制一次）
            if (!btnBShowingProgress) {
                btnBShowingProgress = true;
                StickCP2.Display.fillRect(30, 45, 180, 35, COLOR_BG);
                StickCP2.Display.setTextSize(1);
                StickCP2.Display.setTextColor(COLOR_WARN);
                StickCP2.Display.setCursor(70, 48);
                StickCP2.Display.print("Hold for Config...");
                StickCP2.Display.drawRect(30, 60, 180, 15, COLOR_WARN);
            }

            // 只有进度变化时才更新进度条
            if (progress != btnBLastProgress) {
                StickCP2.Display.fillRect(32, 62, progress, 11, COLOR_HEADER);
                btnBLastProgress = progress;
            }
        }

        // 长按3秒进入配置
        if (held >= 3000 && !btnBLongTriggered) {
            btnBLongTriggered = true;
            startConfigMode();
            return;
        }
    } else {
        // 松开B键
        if (btnBPressStart > 0) {
            unsigned long held = millis() - btnBPressStart;

            // 短按 (<1秒): 返回主页
            if (!btnBLongTriggered && held < 1000 && screenOn) {
                displayMode = 0;
                drawDisplay();
            } else if (btnBShowingProgress) {
                // 长按中途松开，重绘界面
                drawDisplay();
            }
        }
        btnBPressStart = 0;
        btnBLongTriggered = false;
        btnBShowingProgress = false;
        btnBLastProgress = -1;
    }

    if (screenOn) {
        // 数据更新后立即刷新显示
        if (dataUpdated) {
            dataUpdated = false;
            drawDisplay();
            lastDisplayRefresh = millis();
        }

        // 定时刷新显示 (长按B时不刷新)
        if (btnBPressStart == 0 && millis() - lastDisplayRefresh >= DISPLAY_REFRESH_INTERVAL) {
            lastDisplayRefresh = millis();
            drawDisplay();
        }
    }

    delay(20);
}
