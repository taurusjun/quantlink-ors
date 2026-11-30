# SimNow normal 下单 smoke

适用：`/etc/quantlink/instances/ors-simnow/ors.cfg`（normal，非 7x24）。

```text
TRADE_FRONT=tcp://182.254.243.31:30001
MD_FRONT=tcp://182.254.243.31:30011
ACCOUNT_ID=142266
```

## 1. 启动 ORS normal

```bash
/opt/quantlink/ors/bin/quantlink-ors-start.sh
tail -f /var/log/quantlink/instances/ors-simnow/ors.log
```

normal 前端结算确认可能延迟数分钟。必须先看到：

```text
ors.session.settlement_confirmed
ors.startup.position_ready
```

再发单；不要在 login 后立刻 `ReqOrderInsert`。

## 2. 发单（只开仓，不自动平仓）

`live_smoke` 默认会买开+平仓。新版本支持：

```text
SMOKE_OPEN_ONLY=1     买开后直接退出，保留持仓
SMOKE_INSTRUMENT=...  指定合约，默认取 config INSTRUMENTS
SMOKE_PRICE=...       指定基准价；实际买价=基准价+10
```

示例：

```bash
source /etc/quantlink/instances/ors-simnow/ors.env
SMOKE_OPEN_ONLY=1 \
SMOKE_INSTRUMENT=au2612 \
SMOKE_PRICE=800 \
/root/quantlink-ors/build/ors_live_smoke \
  /etc/quantlink/instances/ors-simnow/ors.cfg
```

成功输出：

```text
register clientId=...
buy response type=4 orderId=... error=0
open-only: position left open
```

## 3. 确认成交

```bash
grep -E "ors.order.submitted|ors.order.status|ors.order.trade" \
  /var/log/quantlink/instances/ors-simnow/ors.log | tail -20
```

必须看到：

```text
status=filled / raw_status_name=AllTraded
ors.order.trade
```

## 4. 停止 ORS

```bash
/opt/quantlink/ors/bin/quantlink-ors-stop.sh
```

## 5. 用 quantlink-data 查持仓

不要用临时直连脚本验证。使用 data 仓库的只读查询：

```bash
cd /path/to/quantlink-data
python tools/query_position.py \
  --config /etc/quantlink/instances/ors-simnow/ors.cfg \
  --instrument au2612
```

查询脚本会等待 settlement（默认 600s），只执行 `ReqQryInvestorPosition`，不发单。

## 注意

- normal 30001 的 settlement 回调可能延迟约 5 分钟；等待不足会导致 order/position 回调缺失。
- `SMOKE_PRICE` 只是基准；实际买入价是基准 +10，未成交需要人工检查。
- 同一账户不要同时运行 ORS 和临时 CTP 直连脚本。
- 7x24 使用 `ors-7x24.cfg` 和 40001/40011，不要混用。
