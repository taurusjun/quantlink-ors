# quantlink-ors 行情订阅合约过滤方案

日期：2026-11-28  
范围：`quantlink-ors`，不修改公司 ORS、146 ORS、position 逻辑  
原则：订阅列表是唯一行情过滤点；`INSTRUMENTS` 为空/未配置 = 全市场真实合约，非空 = 白名单；不做 tick 二次过滤；不兼容旧的 `INSTRUMENT` 单数键

## 1. 目标

支持两种明确模式：

### 白名单模式

```ini
INSTRUMENTS = au2612,ag2706
```

只查询/订阅这两个真实合约。

### 全市场模式

```ini
INSTRUMENTS =
```

或配置中不写 `INSTRUMENTS`：

```text
查询所有期货真实合约
订阅所有查询到的真实合约
```

全市场模式与公司 ORS 的**覆盖范围**一致，但不复制公司 ORS 的这个问题：

```text
把 TS / TL / au / ag 等产品代码插入 m_symbolMap
```

要求：

```text
all 模式：
  m_symbolMap 只来自 OnRspQryInstrument 的真实合约
  不接受 OnRtnInstrumentStatus 新增条目
  不订阅产品代码

whitelist 模式：
  m_symbolMap 只保留 INSTRUMENTS 列表中的真实合约
```

目标日志：

```text
INSTRUMENTS = au2612,ag2706
  ors.instrument.definition      只有 au2612、ag2706
  ors.md.subscribe_response      只有 au2612、ag2706
  ors.md.tick                    只有 au2612、ag2706

INSTRUMENTS =
  ors.instrument.definition      只有真实合约，不含 TS/au/ag 产品代码
  ors.md.subscribe_response      与真实合约数一致
```

## 2. 不做什么

1. 不在 `OnRtnDepthMarketData` 增加 symbol 白名单过滤。
2. 不在 `MDHandler::ProcessMDUpdate` 增加过滤。
3. 不读取旧的 `INSTRUMENT` 单数键。
4. 不修改公司 ORS / 146 ORS。
5. 不改变 position、order、RMS 的业务逻辑；只改 instrument universe 和订阅列表。
6. 不创建 `/opt/quantlink/rollback` 备份（按用户要求）。

行情侧只过滤一次：

```text
配置/查询得到真实合约
  -> 构造 m_symbolMap
  -> SubscribeMarketData(m_symbolMap)
  -> CTP 只推这些合约
  -> 回调不再过滤
```

## 3. 当前问题

实测 7x24 启动：

```text
INSTRUMENT=au2612
ors.instrument.status          129 条
ors.instrument.definition      130 条
ors.md.subscribe_response      130 条
```

原因：

```text
CTP 登录后先推 OnRtnInstrumentStatus
  -> ORSServer::OnRtnInstrumentStatus 不过滤
  -> 把产品代码插入 m_symbolMap
  -> SubscribeMarketData 遍历整个 m_symbolMap
```

相关代码：

- `src/session/ORSServer.cpp:669-717`：状态回调直接插入 `m_symbolMap`
- `src/session/ORSServer.cpp:918-922`：有 `INSTRUMENT` 时只查一个
- `src/session/ORSServer.cpp:782-811`：查询结果再插入 map
- `src/marketdata/MdSpi.cpp:116-131`：遍历整个 map 订阅
- `src/config/OrsConfig.cpp:39`：读取单数 `INSTRUMENT`
- `README.md` / `docs/v3`：使用复数 `INSTRUMENTS`

## 4. 配置设计

只接受：

```ini
INSTRUMENTS = au2612,ag2706
```

规则：

- `INSTRUMENTS` 非空：白名单模式，逗号分隔；
- `INSTRUMENTS` 为空或缺失：全市场模式；
- 去除每项首尾空格；
- 白名单中拒绝空项、重复项；
- 不支持 `*`；
- 大小写保持原样，不做品种猜测；
- 不读取 `INSTRUMENT` 单数键。

注意：

如果 190 配置只保留旧的：

```ini
INSTRUMENT = au2612
```

新代码不会再读取它，`INSTRUMENTS` 为空，会进入**全市场模式**。因此部署前必须显式改成：

```ini
INSTRUMENTS = au2612,ag2706
```

或者明确写全市场：

```ini
INSTRUMENTS =
```

修改：

- `src/config/OrsConfig.h`
  - `std::string instrument;` -> `std::vector<std::string> instruments;`
  - 增加 `bool allInstruments` 或通过 `instruments.empty()` 判断；
- `src/config/OrsConfig.cpp`
  - 读取 `INSTRUMENTS`；
  - 空/缺失 -> `instruments` 为空，`allInstruments=true`；
  - 非空 -> trim、拆分、去重校验；
  - 空项/重复项抛配置错误。

启动日志增加模式信息：

```text
ors.instrument.universe
  mode = whitelist | all
  instruments = au2612,ag2706
```

## 4.1 品种元数据与合约元数据分层

产品要求“品种基本信息跟着品种走”，因此需要明确两层模型，不能把所有字段都塞进合约：

```text
Product（品种）
  product_id       au
  exchange_id      SHFE
  product_class    Future
  volume_multiple  1000
  price_tick       0.02
  is_trading       品种级状态

Instrument（合约）
  instrument_id    au2612
  product_id       au
  expire_date      202612
  is_trading       合约级状态
  product 属性     从 Product 继承；CTP 合约字段用于校验/覆盖
```

### 数据来源

CTP `OnRspQryInstrument` 的 `CThostFtdcInstrumentField` 同时提供：

```text
ProductID
ProductClass
ExchangeID
VolumeMultiple
PriceTick
ExpireDate
IsTrading
```

因此：

- `Product` 表从查询到的真实合约按 `ProductID` 聚合；
- `Instrument` 表按 `InstrumentID` 建；
- 品种的 `volume_multiple`、`price_tick` 取该品种真实合约的值；
- 如果同一 `ProductID` 的多个合约出现 `VolumeMultiple` / `PriceTick` 不一致：
  - 记录 P1 `product_attribute_mismatch`；
  - 合约级字段以 CTP 该合约返回值为准；
  - Product 表保留首个/明确配置的规范值，人工复核；
- 如果后续需要 CTP 没有的品种属性（保证金、交易时段、手续费等），另接品种配置表/DB，不从 `OnRtnInstrumentStatus` 推断。

### 与订阅的关系

```text
Product：元数据、状态、RMS/策略参数
Instrument：行情订阅、下单、持仓、成交
```

订阅仍然只使用 `InstrumentID`：

```text
SubscribeMarketData("au2612")
```

不使用：

```text
SubscribeMarketData("au")
```

### 与 `OnRtnInstrumentStatus` 的关系

当前需求下，`OnRtnInstrumentStatus` **不参与** Product/Instrument 构建，也不参与订阅：

```text
OnRtnInstrumentStatus:
    直接忽略（可保留一条汇总日志）
    不新增 Product
    不新增 Instrument
    不更新 m_symbolMap
    不写 CONTRACT_FILE
```

原因：

```text
当前 ORS 没有读取 IsTrading/InstrumentStatus 做下单门禁
真实合约定义来自 OnRspQryInstrument
RMS 只使用 m_symbolMap 中的 RoundLot/Factor，不使用 IsTrading
状态回调与 RMS 定义更新之间没有调用关系
```

如果以后要做“停牌/休市时拒绝下单”，再单独设计状态表和 RMS 检查，不在本次范围。

## 5. 合约构建与订阅

### 5.1 启动查询

白名单模式按 `INSTRUMENTS` 顺序逐个查询：

```text
查 au2612
  -> bIsLast
  -> 查 ag2706
  -> bIsLast
  -> finalize
```

全市场模式查询一次全量：

```text
ReqQryInstrument(空 InstrumentID)
```

原因：

- 白名单通常只有少量合约，逐个查询确定，不拉全市场；
- SimNow 7x24 全量查询在启动窗口内未完成，不能用于白名单；
- 全市场模式本来就需要全量查询；
- 逐个查询的状态机只多一个索引，复杂度可控。

查询节流：

```text
相邻查询间隔 1.1s
单次查询 10s 无响应 -> startup block
```

`ReqQryPosition` 也受同一节流保护，避免紧跟最后一个 instrument query 被 CTP 流控。

### 5.2 `OnRspQryInstrument`

只接受 `ProductClass == '1'` 的真实期货合约。

对每个被接受的合约：

```text
1. 写入/更新 Product 表：
     ProductID -> { ExchangeID, ProductClass, VolumeMultiple, PriceTick, IsTrading }

2. 写入/更新 Instrument 表：
     InstrumentID -> { ProductID, ExpireDate, IsTrading, ... }
```

白名单模式：

```text
InstrumentID 在 INSTRUMENTS 列表内 -> 写入 Product / Instrument 表
不在白名单 -> 只计数，不写 map，不打 definition 日志
```

全市场模式：

```text
ProductClass == '1' 的真实合约 -> 全部写入 Product / Instrument 表
```

注意：

- `ProductID` 是品种键，`InstrumentID` 是合约键；
- `Product` 表用于 ticksize、multiplier、品种状态；
- `Instrument` 表用于订阅、订单、持仓；
- 同一 Product 的属性冲突要打 P1 并人工复核。

共同规则：

- 查询错误：记录 P1，设置 `startupBlocked_`，不订阅；
- `bIsLast` 时：
  - 白名单模式：还有下一个合约 -> 查询下一个；没有下一个 -> 检查所有配置合约是否都找到；
    - 有缺失：记录缺失列表，设置 `startupBlocked_`，不订阅；
    - 全部找到：`m_symbolMap.size() == instruments.size()` 后订阅；
  - 全市场模式：只要求 `m_symbolMap` 非空；
    - 为空：block；
    - 非空：订阅 map 中的全部真实合约。

### 5.3 `OnRtnInstrumentStatus`

当前需求下直接跳过：

```cpp
void ORSServer::OnRtnInstrumentStatus(CThostFtdcInstrumentStatusField* p)
{
    // 不参与合约定义、订阅、RMS 定义
    return;
}
```

可选：保留一条 debug/汇总日志用于排障，但不解析为合约。

关键：

- **绝不**在状态回调里新增 `m_symbolMap` 或 Product/Instrument；
- 不再为产品代码生成 `RoundLot=1 / PriceTick=0.1` 的假定义；
- 状态回调不参与 `SubscribeMarketData`；
- 状态回调不写 `CONTRACT_FILE`；
- RMS 的 instrument definition map 只来自 `OnRspQryInstrument`；
- 未来若需要盘中状态门禁，单独设计，不在本次范围。

### 5.4 `SubscribeMarketData`

保持现有遍历 `m_symbolMap` 的方式：

```cpp
for (const auto& [symbol, data] : m_symbolMap) {
    SubscribeMarketData(symbol);
}
```

因为此时 map 已只包含：

```text
白名单模式：白名单真实合约
全市场模式：查询到的全部真实合约
```

建议增加日志：

```text
ors.md.subscribe
  mode = whitelist | all
  count = m_symbolMap.size()
  instruments = ...
```

### 5.4.1 MD 重连

CTP 订阅随 MD 连接失效。`OnRspUserLogin` 成功后：

```cpp
if (server_.m_connected.load() && !server_.m_symbolMap.empty()) {
    SubscribeMarketData();
}
```

- 首次启动：`m_connected == false`，跳过；由 `OnRspQryInstrument` 完成后的正常路径订阅。
- MD 重连：ORS 已 ready，`m_symbolMap` 稳定且非空，重新订阅。

7x24 实测：断线前 10 tick；重连后重新出现 `ors.md.subscribe`，订阅响应 2 个，tick 恢复到 84。

### 5.4.2 订阅 ACK（只告警，不阻断）

`SubscribeMarketData` 记录本轮 `expected` 合约集合；`OnRspSubMarketData` 按合约记录 `acked` / `failed`。

收齐或 10s 超时后：

```text
全部 acked：
  ors.md.subscribe_ack_ready

有 failed / missing / timeout：
  ors.md.subscribe_ack_failed
  severity = P1
```

订阅 ACK 结果**不设置** `startupBlocked_`，不阻断启动，只报警和打日志。

### 5.5 行情回调

`CMdSpi::OnRtnDepthMarketData`、`MDHandler::ProcessMDUpdate` 不改。

原因：

- CTP 的行情推送以 `SubscribeMarketData` 的订阅集合为边界；
- 订阅列表正确后，回调不需要重复过滤；
- 避免多处过滤导致行为不一致和维护成本。

## 6. 测试

### 6.1 配置测试

新增 `tests/unit/OrsConfigTest.cpp` 或复用现有配置测试：

- `INSTRUMENTS=au2612` -> 1 个，whitelist；
- `INSTRUMENTS=au2612, ag2706` -> trim 后 2 个，whitelist；
- `INSTRUMENTS=` -> all；
- 不写 `INSTRUMENTS` -> all；
- 只写 `INSTRUMENT=au2612` -> all（旧键完全不读取，不警告）；
- `au2612,` -> 空项错误；
- `au2612,au2612` -> 重复错误；
- 大小写原样保留。

### 6.2 过滤逻辑测试

把白名单判断/已找到集合抽成可测的小逻辑，覆盖：

- 全市场模式：`OnRspQryInstrument` 的真实合约进入 map；
- 全市场模式：`OnRtnInstrumentStatus` 的 `TS`/`au` 不进入 map；
- 白名单模式：`au2612` 进入 map，`TS` 不进入；
- 白名单模式：缺失配置合约时 block；
- 全市场模式：map 非空不 block；
- 订阅列表只含 map 中的真实合约。

### 6.3 190 构建

```bash
cd /root/quantlink-ors
cmake --build build -j4 --target ors_ctp
ctest --test-dir build --output-on-failure
```

### 6.4 7x24 实机验收

白名单模式：

```ini
INSTRUMENTS = au2612,ag2706
```

检查：

```text
ors.instrument.definition       count = 2
ors.md.subscribe_response       count = 2
ors.md.tick                     仅 au2612、ag2706
ors.startup.position_ready
ors.startup.orders_flat
```

全市场模式：

```ini
INSTRUMENTS =
```

检查：

```text
ors.instrument.definition       只有真实合约
ors.md.subscribe_response       与真实合约数一致
不得出现 TS/TL/au/ag 等产品代码
```

## 7. 影响范围

代码：

- `src/config/OrsConfig.h`
- `src/config/OrsConfig.cpp`
- `src/session/ORSServer.h`
- `src/session/ORSServer.cpp`
- `tests/unit/OrsConfigTest.cpp`（新增）
- `tests/unit/InstrumentFilterTest.cpp`（新增或合并）
- `CMakeLists.txt`（注册测试）
- `README.md`
- `docs/v3/l0-ors-design.md`

190 配置：

- `/etc/quantlink/ors.cfg`
- `/etc/quantlink/instances/ors-simnow/ors.cfg`
- `/etc/quantlink/instances/ors-simnow/ors-7x24.cfg`

白名单示例：

```ini
INSTRUMENTS = au2612,ag2706
```

全市场示例：

```ini
INSTRUMENTS =
```

不修改：

- `src/marketdata/MdSpi.cpp`（除订阅日志外）
- `src/marketdata/MDHandler.cpp`
- position / order / RMS 业务逻辑
- 公司 ORS / 146 ORS

## 8. 风险与回滚

风险：

1. 全市场模式会订阅大量真实合约，MD、Aeron、日志和策略负载都会上升；这是显式选择。
2. 旧配置只有 `INSTRUMENT` 时，新代码会进入全市场模式；部署前必须显式写 `INSTRUMENTS`，旧键不读取、不警告。
3. 白名单拼错/缺失会导致启动 block；这是有意的，避免静默少订阅。
4. 白名单是启动时固定集合；盘中新增合约不会自动加入，需要重启。
5. 不做 tick 二次过滤，正确性依赖 CTP 按订阅推送；这是接受的边界。
6. 全市场模式仍不能把 `OnRtnInstrumentStatus` 的产品代码当作合约。

回滚：

- 代码：`git revert <commit>`；
- 配置：按新结构恢复 `INSTRUMENTS`，并回退代码；
- 按用户要求不创建 `/opt/quantlink/rollback` 备份。

## 9. 验收标准

1. `INSTRUMENTS=au2612,ag2706`：只订阅两个合约。
2. `INSTRUMENTS=` 或不配置：订阅查询到的全部真实期货合约。
3. 两种模式都不出现 `TS/TL/au/ag` 等产品代码。
4. `OnRtnInstrumentStatus` 不新增 `m_symbolMap` 条目。
5. 白名单缺失/空项/重复项时报配置错误。
6. 190 `ctest` 全通过。
7. 7x24 启动后 `ors.md.tick` 符合当前模式。
8. `ors.startup.position_row` / `position_ready` 和 SIGUSR2 行为不受影响。
9. Product 表能从 `OnRspQryInstrument` 建立 `au -> {VolumeMultiple, PriceTick, ExchangeID}`。
10. Instrument 表保留 `au2612 -> product_id=au`，订阅仍按 `au2612`。
11. Product 属性冲突时产生 P1 `product_attribute_mismatch`，不静默覆盖。
