/**
 * @file config.h
 * @brief 用户配置文件 - 修改此文件以适配您自己的数据服务
 *
 * 使用说明:
 * 1. 修改 API 地址为您自己的服务器
 * 2. 修改默认 WiFi 配置 (也可以通过设备网页配置)
 * 3. 根据需要调整币种列表和其他参数
 */

#ifndef CONFIG_H
#define CONFIG_H

// ============== API 配置 ==============
// K线数据接口 (返回价格数据)
#define API_CANDLES     "http://108.61.161.56:8080/candles/"

// Polymarket 数据接口 (返回预测市场数据)
#define API_POLY        "http://108.61.161.56:8080/poly/"

// AI 交易状态接口 (返回 AI 策略状态)
#define API_AI_STATUS   "http://quanttides.mynatapp.cc/latest_status.json"

// AI 接口认证 (Basic Auth, Base64编码的 用户名:密码)
#define API_AI_AUTH     "Basic c2l0b24wMTpzaXRvbjAx"

// ============== 网络配置 ==============
// HTTP 请求超时时间 (毫秒)
#define HTTP_TIMEOUT            5000

// 数据获取间隔 (毫秒) - 值越大越省电
#define DATA_FETCH_INTERVAL     15000

// 显示刷新间隔 (毫秒)
#define DISPLAY_REFRESH_INTERVAL 15000

// ============== 默认 WiFi 配置 ==============
// (首次使用时的默认值，可通过设备网页修改)
#define DEFAULT_WIFI_SSID       "YL"
#define DEFAULT_WIFI_PASSWORD   "YL666666"

// AP 配置模式 (长按B键3秒进入)
#define AP_SSID                 "CryptoWatch"
#define AP_PASS                 "12345678"

// ============== 电源管理配置 ==============
// 屏幕自动关闭时间 (毫秒)
#define SLEEP_TIMEOUT           30000

// IMU 唤醒灵敏度 (值越小越灵敏)
#define IMU_THRESHOLD           0.5f

// 剧烈摇晃检测阈值 (触发数据刷新)
#define IMU_SHAKE_THRESHOLD     2.5f

// 屏幕亮度 (0-255)
#define SCREEN_BRIGHTNESS       80

// 省电模式 CPU 频率 (MHz)
#define CPU_FREQ_LOW            80

// 正常模式 CPU 频率 (MHz)
#define CPU_FREQ_NORMAL         240

// ============== 其他配置 ==============
// 按钮防抖时间 (毫秒)
#define BUTTON_DEBOUNCE         500

#endif // CONFIG_H
