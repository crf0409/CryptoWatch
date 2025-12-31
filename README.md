# CryptoWatch - DIY 量化程序员手表

> 宝可梦风格的加密货币行情 & Polymarket 预测市场手表

![Platform](https://img.shields.io/badge/Platform-M5StickC%20Plus2-blue)
![License](https://img.shields.io/badge/License-MIT-green)

## 效果展示

![上手效果](img.jpg)

🎬 [观看演示视频](look.mp4)

```
    ╔═══════════════════════════╗
    ║  BTC  88,496  ▲ +2.3%    ║
    ║  ETH   2,976  ▼ -0.5%    ║
    ║  SOL     125  ▲ +1.2%    ║
    ║  XRP    2.18  ● +0.0%    ║
    ╚═══════════════════════════╝
```

## 功能特性

- **实时行情** - BTC/ETH/SOL/XRP 价格追踪
- **Polymarket** - 预测市场涨跌概率
- **AI 策略** - 量化交易信号展示
- **抬腕亮屏** - 像 Apple Watch 一样智能唤醒
- **超长续航** - 息屏省电模式

## 硬件需求

| 组件 | 型号 |
|------|------|
| 主控 | M5StickC Plus2 |
| 屏幕 | 1.14" TFT (135x240) |
| 电池 | 120mAh 锂电池 |

## 快速开始

### 1. 安装 PlatformIO

```bash
pip install platformio
```

### 2. 克隆项目

```bash
git clone https://github.com/xxx/CryptoWatch.git
cd CryptoWatch
```

### 3. 配置你自己的数据服务

打开 `src_build/config.h` 文件，修改以下配置:

```cpp
// ============== API 配置 ==============
// K线数据接口 - 返回加密货币价格
#define API_CANDLES     "http://your-server:8080/candles/"

// Polymarket 接口 - 返回预测市场数据
#define API_POLY        "http://your-server:8080/poly/"

// AI 策略接口 - 返回量化交易信号 (可选)
#define API_AI_STATUS   "http://your-server/latest_status.json"

// AI 接口认证 (如果需要 Basic Auth)
#define API_AI_AUTH     "Basic base64编码的用户名:密码"
```

#### API 接口规范

**K线接口** (`API_CANDLES + 币种`)
```
GET /candles/BTC
响应: {"price": 88496.5, "change": 2.3}
```

**Polymarket接口** (`API_POLY + 币种`)
```
GET /poly/BTC
响应: {"up": 45, "down": 55}
```

**AI策略接口** (`API_AI_STATUS`)
```
GET /latest_status.json
响应: {
  "BTC": {"position": 2, "action": "Hold"},
  "ETH": {"position": -1, "action": "Sell"}
}
```

> 你可以用 Python/Node.js 搭建简单的数据聚合服务，从 OKX/Binance 等交易所拉取数据

### 4. 编译上传

```bash
pio run -t upload
```

### 5. 配置 WiFi

- 长按 B 键 3 秒进入配置模式
- 连接 WiFi: `CryptoWatch` / 密码: `12345678`
- 访问 `192.168.4.1` 配置你的 WiFi

## 操作指南

| 操作 | 功能 |
|------|------|
| 抬腕 | 亮屏 |
| 按 A | 切换币种详情 |
| 按 B | 返回主页 |
| 长按 B (3s) | WiFi 配置模式 |
| 剧烈摇晃 | 强制刷新数据 |

## 界面预览

### 主页 - 四币概览
```
┌─────────────────────┐
│ BTC  88496  ▲  45% │
│ ETH   2976  ▼  52% │
│ SOL    125  ▲  61% │
│ XRP   2.18  ●  48% │
└─────────────────────┘
```

### 详情页 - 单币信息
```
┌─────────────────────┐
│      ◆ BTC ◆       │
│    $ 88,496.20     │
│   ▲ +2.3% (15min)  │
│                     │
│  Poly: 45% / 55%   │
│  AI: Hold [+2]     │
└─────────────────────┘
```

## 数据源

| 数据 | 来源 | 刷新频率 |
|------|------|----------|
| K线价格 | OKX API | 15s |
| Polymarket | 自建聚合 | 15s |
| AI 信号 | QuantTides | 15s |

## 项目结构

```
├── src_build/
│   ├── main.cpp      # 主程序
│   └── config.h      # 用户配置 (API/WiFi等)
├── src/
│   └── M5StickCPlus2.h
├── platformio.ini    # PlatformIO 配置
└── README.md
```

## 搭建自己的数据服务

如果你想搭建自己的数据后端，这里是一个简单的 Python 示例:

```python
# server.py - 简单的数据聚合服务
from flask import Flask, jsonify
import requests

app = Flask(__name__)

@app.route('/candles/<symbol>')
def get_candles(symbol):
    # 从 OKX 获取价格 (示例)
    url = f"https://www.okx.com/api/v5/market/ticker?instId={symbol}-USDT-SWAP"
    resp = requests.get(url).json()
    data = resp['data'][0]
    return jsonify({
        "price": float(data['last']),
        "change": float(data['changePercent24H'])
    })

@app.route('/poly/<symbol>')
def get_poly(symbol):
    # 返回 Polymarket 预测数据 (需要自己实现数据源)
    return jsonify({"up": 50, "down": 50})

if __name__ == '__main__':
    app.run(host='0.0.0.0', port=8080)
```

部署到你的服务器后，修改 `config.h`:
```cpp
#define API_CANDLES  "http://你的服务器IP:8080/candles/"
#define API_POLY     "http://你的服务器IP:8080/poly/"
```

## 自定义开发

### 添加新币种

编辑 `src_build/main.cpp`:

```cpp
const char* SYMBOLS[] = {"BTC", "ETH", "SOL", "XRP", "DOGE"};
const char* INST_IDS[] = {"BTC-USDT-SWAP", "ETH-USDT-SWAP", ...};
```

### 调整省电参数

编辑 `src_build/config.h`:

```cpp
#define SLEEP_TIMEOUT     30000   // 息屏超时 (ms)
#define SCREEN_BRIGHTNESS 80      // 屏幕亮度 (0-255)
#define DATA_FETCH_INTERVAL 15000 // 数据刷新间隔 (ms)
```

## FAQ

**Q: 为什么数据不更新？**
> 检查 WiFi 连接，或摇晃手表强制刷新

**Q: 如何重置 WiFi 配置？**
> 长按 B 键 3 秒进入配置模式

**Q: 续航多久？**
> 正常使用约 2-4 小时，开启省电模式可延长

## 致谢

- [M5Stack](https://m5stack.com/) - 硬件平台
- [M5Unified](https://github.com/m5stack/M5Unified) - 统一驱动库
- [ArduinoJson](https://arduinojson.org/) - JSON 解析

## License

MIT License - 随便用，记得 Star

---

*Made with mass amounts of mass amounts by mass amounts of mass amounts*

> **提示**: 如需帮助或有问题，可以在 GitHub Issues 中提问
