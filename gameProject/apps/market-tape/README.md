# 成交脉冲图

一个 Godot 4 程序，支持桌面与 Android。单张图用时间和价格定位逐笔成交，保留主动买卖、成交密度、历史价位堆积及最新成交之后的短期情景。

## 启动

在项目上级目录运行下列命令，或用 Godot 项目管理器导入本目录的 `project.godot` 后运行。已验证 Godot 4.7.2 和 GL Compatibility 渲染器。界面使用系统中文字体。

```bash
godot --path market-tape
```

套利研究工具可自动下载 BTC、ETH、SOL 的公开现货、永续分钟行情和已结算资金费，比较等量现货多头与永续空头在不同持有时间、交易成本下的结果。筛查包含 maker/taker 两档费率情景，以及资金费门槛和「基差＋资金费」组合入场门槛。

```bash
python3 market-tape/validation/carry_arbitrage.py --days 7 --out /tmp/okx-carry
python3 market-tape/validation/carry_arbitrage.py --offline --out /tmp/okx-carry
```

输出包含原始数据、逐笔研究账本和结果 JSON。分钟开盘价格用于成交近似，报告会列出缺失窗口、费用、交易摩擦和资金费。该工具处于研究验证阶段，实盘套利执行及双腿成交验证尚待完成。 [套利验证结果与限制](validation/REPORT_CARRY_ARBITRAGE.md) · [多品种成本过滤回测](validation/REPORT_OKX_MULTI_ASSET_COST_GATE.md)

`single_leg_vol_momentum.py` 可回放“当前 10 分钟波动超过历史均值后顺势做单腿”的规则，包含手续费、滑点和训练／独立测试分段。 [单腿波动顺势回测](validation/REPORT_SINGLE_LEG_VOL_MOMENTUM.md)

`okx_maker_shadow.py` 只读订阅 OKX `books5` 和 `trades-all`，影子模拟挂单、库存和 maker 费用，不会发送真实订单。 [做市策略影子实测](validation/REPORT_OKX_MAKER_SHADOW.md)

历史 1 分钟 OHLC 可用于筛选理论波动机会，但不能复原排队成交。 [做市历史机会筛选](validation/REPORT_MAKER_HISTORICAL_OPPORTUNITY.md)

`spot_grid_replay.py` 可回放普通 BTC 现货网格，支持 0.5%～2% 网格、不同层数和每日重置中心，并与 50% BTC／50% USDT 买入并持有基线比较。 [BTC 网格回测](validation/REPORT_BTC_GRID.md)

`regime_switch_replay.py` 将趋势、震荡、基差和空仓状态合并回放，记录每个分支的独立收益。 [状态切换回测](validation/REPORT_REGIME_SWITCH.md)

`tick_trade_replay.py` 读取 OKX 官方逐笔成交日档；信号按分钟窗口形成，但进场、止盈和止损均按后续逐笔成交价格回放。 [逐笔成交回放](validation/REPORT_TICK_TRADE_REPLAY.md)

SOL 循环套利还支持近 90 天回放。运行 `python3 market-tape/validation/sol_profit_exit.py --collect --out /tmp/sol-profit-exit`，模拟净收益覆盖全部成本后退出、随后重新建仓。结果计入期末未平仓盈亏，并输出不同退出门槛的对照。 [SOL 盈利退出回放](validation/REPORT_SOL_PROFIT_EXIT.md)

5 分钟止盈止损高频循环还会固定测试止盈 1、3、5 USDT与止损 −1、−3、−5 USDT，识别小于一轮开平仓成本的止损线。 [SOL 高频止盈止损回放](validation/REPORT_SOL_HIGH_FREQ_EXIT.md)

参数网格会在前 60 天固定候选组合，再用后 30 天独立检验 315 组止盈、止损和最长持仓组合。 [SOL 参数组合独立检验](validation/REPORT_SOL_PARAMETER_GRID.md)

分开建仓的 10／15 分钟价差也可以回放。第一腿成交后等待 5 分钟再成交第二腿，报告会计入单腿暴露、四腿成本和价差阈值。 [SOL 分开建仓回放](validation/REPORT_SOL_LEGGED_SPREAD.md)

还可以测试第一腿先判断盈利，亏损时再开第二腿对冲的两阶段规则。回放会分别统计第一腿直接退出、对冲后盈利退出和最长持仓强制退出。 [SOL 自适应对冲回放](validation/REPORT_SOL_ADAPTIVE_HEDGE.md)

应用默认打开 OKX 的 **BTC-USDT** 实时图。顶部的 **虚拟币／股票／期权** 使用当前 OKX 公开目录，三类共用同一张成交图。可以从快捷品种进入，也可以在当前分类内搜索，按 **Ctrl+F** 聚焦桌面搜索。

- **虚拟币** 可搜索 `BTC-USDT` 等现货及受支持的合约。
- **股票** 可搜 `NVDA`、`TSLA`、`ANTHROPICUSDT`。列表按 OKX 的股票分类收录代币化股票、股票永续、交割期货和 X-Perp，并标明产品类型。
- **期权** 可按 `BTC`、到期日、行权价、`看涨`、`看跌` 或完整合约代码搜索公开订单簿合约。价格显示对应权利金币种。OKX 的股票代币「简易期权」采用场外询价，入口和数据链路与公开期权订单簿不同。

新接入的股票和期权先展示逐笔、报价及已发生趋势。既有 Anthropic 合约继续使用原来的验证模型。OKX 产品可见性和交易权限随地区和账户而异。

桌面端可通过 **模拟** 查看四个模拟交易时段，历史载入后模拟成交与报价继续推进。选择 **5 分钟**、**30 分钟**、**2 小时**或**全部**切换范围。滚轮缩放，拖动历史区平移，悬停查看价位和成交量，点击 **回到最新** 或按 **Home** 恢复跟随。时间统一显示为 UTC。

## Android 安装与通知

在 Android 手机上打开签名 APK 安装。手机端直接打开 OKX 竖屏实时盘，默认显示最近五分钟的成交。选择顶部分类后，点 **搜品种** 或通过主图上方的快捷品种切换。点 **行情详情** 查看买一卖一、主动净量、成交量、数据覆盖及跨市场状态。单指拖动主图查看历史，双指缩放，点按查看价位。打开 **关注 → 测试通知**，按系统提示允许通知。随后在通知栏找到 **成交脉冲图 · 测试通知**。已拒绝权限时，可以从系统的应用通知设置重新开启。测试通知不记录为交易信号。

正式提醒使用同一个 Android 本地通知渠道。请让应用留在前台接收实时行情。切到后台或锁屏后，系统可能暂停行情监测。退出应用会停止监测。验证记录和关注列表保存在各自设备上。

### 检测手机连通性

打开 **行情详情 → 网络设置 → 重新检测**，查看当前路由的 HTTPS、逐笔成交和买一卖一三项结果。应用先连接当前标的，再分批连接关注列表。遇到 OKX 限流时会冷却并自动重试。

逐笔连接暂不可用而 HTTPS 接口仍可达时，主图可切换为 **HTTPS 采样**。应用每隔 5 秒发起一轮查询，采样可能缺笔，并暂停预测和使用采样生成行情提醒。收到有效的实时逐笔后会回到实时主图。

地址留空时使用 OKX 直连。手机能访问自有的 HTTPS 中转时，可在这里输入其源地址并保存。中转只转发公开的 OKX 行情。[中转使用说明](tools/README.md)

本地构建需要匹配的 Godot Android 导出模板和已配置的 JDK／Android SDK。在项目上级目录运行 `godot --headless --path market-tape --export-debug Android /绝对路径/MarketTape-Android.apk`。覆盖安装旧版本时需沿用同一签名密钥。

[Godot Engine 许可](https://godotengine.org/license/)

## 后台关注与提醒

点击 OKX 品种卡片旁的 **☆** 加入关注，再点 **★** 取消。**关注** 按钮打开列表，可查看报价状态和适用的方向验证进度。应用会保存关注列表。切换品种、查看回放或最小化窗口时，自选继续在应用内接收报价。关闭应用即停止后台关注。

首次普通启动时，默认关注 OKX 的 `BTC-USDT`、`ETH-USDT`、`SOL-USDT` 和 `XRP-USDT` 现货。已有的关注配置保留，取消全部关注后再次启动也会保留空列表。

当前提醒评估未来约 5 秒的盘口方向。每个标的的上涨和下跌分别用真正到期的实时盘口验证。方向正确且到期盘口越过起点买卖价差时计为命中，持平和丢失到期报价也计入总数。最近 14 个 UTC 日内，须至少有 3 个已完成日期各有 20 次以上验证且当天命中率达到 80%。有足够样本的已完成日期一并计入整体评分，合计至少 100 次、整体命中率达到 80%、95% Wilson 下界高于 70% 后才允许提醒。同一标的至少间隔一分钟。买卖和多空操作由用户自行决定。

[ANTHROPIC 盘口队列、跨市场信号与延迟回测](validation/REPORT_SELECTIVE_DIRECTION.md)

系统在应用内显示提醒，Linux 桌面在可用时也通过 `notify-send` 显示本地通知。模拟和回放记录不参与实时提醒验证。

## 跨市场领先监测

打开支持参考市场的 OKX 实时报价，图上标题栏会显示跨市场状态。鼠标停留在状态上可以查看参考成交位移、OKX 中间价变化、主动净额占比和买卖一队列失衡。星标标的可以在后台持续监测。主图和后台同时关注同一标的时，共用主图的 OKX 连接。

OKX 主图使用公开逐笔和买一卖一。Binance 只提供已明确对应的公开参考成交，例如 BTC、ETH、ETC 的 USDT 现货或永续，以及 OKX 的 `ANTHROPIC-USDT-SWAP` 对应的 Binance `ANTUSDT` 永续。参考移动由两个相邻的一秒成交窗口确认，初始位移要求至少 4 个基点。当 OKX 中间价同向变动尚未达到参考位移的 45%，并有随后发生的同向主动成交及盘口支持时，标记“领先候选”。陈旧、反向或已跟随的行情会显示相应状态。其他 OKX 交易对仍可搜索和查看主图。 [OKX 公共行情](https://app.okx.com/docs-v5/trick_en/) · [Binance 公共参考行情](https://developers.binance.com/en/docs/catalog/core-trading-derivatives-trading-usd-s-m-futures/api/ws-streams/market)

每次独立候选在约 5 秒后以 OKX 实时盘口复核，跨市场规则的验证记录独立保存。候选出现在主图时仍可能处于验证阶段。已关注标的的对应方向满足上述多日 80% 规则后，才允许发送本地提醒。下单由用户在 OKX 完成。

## 读图

- **历史与当前成交**。每格汇总一个时间段、一个价格档的成交。上边青色编码主动买量，下边橙红色编码主动卖量，中间灰色编码未知量。亮度随总成交量增加，同格可同时出现买卖。历史区按实际经过时间定位成交，成交空档保留为空白。图中的净量是主动买量减主动卖量。数据源未给方向时，系统先尝试用成交前两秒内的有效报价中间价判定，再尝试用最近的价格变化，证据不足时保留未知。
- **历史筹码估计与近期动能**。最右侧与成交区域共享价格轴。每档底条的长度表示窗口内该价位的累计成交额，亮条表示成交股数按时间距离窗口右端的远近加权后的估计值，半衰期为六小时。悬停价位可看近 5 分钟成交额、源数据已标主动买卖成交额，以及此前 25 分钟的每分钟成交额。已加载的成交时间跨度覆盖两段且前段成交额大于零时显示倍数。窗口缩短或数据正在回补时，浮窗显示实际成交跨度。该分布反映近期成交堆积。识别当前持有人、持仓量和成本需要对应的持仓数据。[筹码动能研究与逐笔复验](validation/REPORT_CHIP_MOMENTUM.md)
- **近 15 分钟已实现趋势**。程序对观察时点之前的成交价分段取中位数，再结合首尾变化、中位斜率和该段波动判断上涨、下跌或震荡。至少需要约五分钟连续样本，读数会标出实际观察时长。发生断档后重新累计。平移到历史时，以当前视图右端作为观察时点。主图中的虚线段表示符合阈值的历史趋势。
- **未来情景**。以最后一笔实际成交为起点，可看未来 1、5、10 或 15 分钟。中线保留最新成交价，红色上半区和蓝色下半区分别标出上涨与下跌的到期概率，持平概率标在时间刻度下方。概率来自已经到期的历史样本，色带边界按近期成交波动扩展。样本不足时保留色带和方向标签，并留空概率数值。成交断档或实时数据过旧时暂停外推。[走步验证报告](validation/REPORT.md)

## 实时美股

股票行情适配器保留命令行入口。美股使用 Alpaca 私有凭据认证，凭据从进程环境读取。

```bash
read -rp "Alpaca API Key ID: " APCA_API_KEY_ID
read -rsp "Alpaca Secret Key: " APCA_API_SECRET_KEY
printf '\n'
export APCA_API_KEY_ID APCA_API_SECRET_KEY
godot --path market-tape -- --provider=alpaca --live=AAPL
```

默认 `MARKET_TAPE_ALPACA_FEED=iex`，覆盖 IEX 单个交易所。账户有实时 SIP 权限时可设为 `sip`，使用美国市场综合行情。程序通过 WebSocket 订阅逐笔成交和报价，并通过 HTTPS 为同一源回补历史。历史范围默认最近 7 个自然日，可用 `MARKET_TAPE_HISTORY_DAYS` 配置为 1–90 日。每次历史请求最多处理最近 40,000 条记录。窗口右下方显示已加载的时间覆盖，截取和补采缺口也在这里标出。报价数据随实时订阅接收，历史回补使用历史逐笔成交。

[逐笔历史 API](https://docs.alpaca.markets/us/reference/stocktradesingle-1) · [实时行情协议](https://docs.alpaca.markets/us/docs/real-time-stock-pricing-data) · [行情源与权限](https://docs.alpaca.markets/us/docs/market-data-faq)

## 实时 A 股

启动已登录的本机富途 OpenD，确认账户开通沪深对应行情权限。用可安装 Python 包的环境执行 `python3 -m pip install futu-api`，再通过命令行打开标的。启动环境支持用 `MARKET_TAPE_PYTHON` 指定 Python 解释器，并用 `MARKET_TAPE_FUTU_PORT` 覆盖默认本机端口 `11111`。

```bash
godot --path market-tape -- --provider=ashare --live=600519.SH
```

程序接收逐笔推送及账户允许的买一卖一，回补最近最多 1,000 笔。富途提供收包时间的盘口会显示“接收”，该时间戳仅用于显示。价格使用人民币，成交量和盘口量使用股数。客户端连接本机 OpenD，账户登录和行情权限由 OpenD 管理。

[OpenD 安装](https://openapi.futunn.com/futu-api-doc/quick/opend-base.html) · [富途行情权限](https://openapi.futunn.com/futu-api-doc/intro/authority.html) · [富途逐笔接口](https://openapi.futunn.com/futu-api-doc/quote/get-ticker.html)

## 实时 OKX 现货与 USDT 永续

点选常用现货或搜索 `BTC-USDT`、`ETH-USDT` 等交易对。连接使用公开接口，无需 API 密钥。逐笔方向来自交易所返回的主动方，买一卖一和成交量按基础币计，价格按报价币计。

BTC-USDT 的 5、10、15 分钟和 ETH-USDT 的 5、10 分钟已接入现货逐笔校准区间。满足连续成交条件时，主图结合短期成交波动和最近 30 分钟波动。悬停未来区可以查看目标时长的留出期实测覆盖。当 30 分钟样本还在加载或有成交断档时，主图显示参考区间。红蓝概率继续表示已到期历史样本的涨跌频率。 [BTC、ETH、ETC 回测与复现](validation/REPORT_CRYPTO.md)

搜索 `ANTHROPICUSDT` 或完整代码 `ANTHROPIC-USDT-SWAP` 可打开 Anthropic USDT 永续。USDT 永续的成交量和盘口量通过 OKX 合约规格转换为基础单位，保留原始合约张数。Anthropic 的 5、10、15 分钟情景使用同一合约转换后逐笔校准。样本足够时取最近 30 分钟波动，至少需要五分钟连续行情。悬停未来区可查看选定时长的留出期端点覆盖率。 [Anthropic 验证报告与复现](validation/REPORT_ANTHROPIC.md)

```bash
godot --path market-tape -- --provider=okx --live=BTC-USDT
godot --path market-tape -- --provider=okx --live=ANTHROPICUSDT
```

历史默认请求最近 30 分钟，可通过 `MARKET_TAPE_OKX_HISTORY_MINUTES` 设为 1–180 分钟，另受 8,000 条历史记录上限约束。程序显示实际覆盖范围及回补缺口。`MARKET_TAPE_OKX_REGION` 可选择与你的 OKX 服务对应的 `global`、`us` 或 `eea` 接口，可用交易对和服务以相应区域为准。

[OKX 公共行情 API](https://www.okx.com/docs-v5/en/#order-book-trading-market-data-ws-all-trades-channel)

## NVDA 5／10 分钟方向观察

在 **股票** 中打开 `NVDA-USDT-SWAP`，用主图上方的 **观察 5 分／观察 10 分** 切换持有预期。模型读取四个时间窗的中间价变化、两个时间窗的主动买卖成交额、买卖一失衡、深度和价差。训练目标使用延迟后的买卖报价，分别估算多向与空向扣费后的收益。两边估计冲突、缺少新鲜盘口或逐笔订阅，以及独立验证未达标时，主图显示观望原因。方向命中率和扣费盈利率分别显示在行情详情，桌面可在试单状态处悬停查看。

实时观察使用 WebSocket 行情。HTTPS 采样和回放无法生成该模式的提示。已发布规则的进场时限和持有窗口分开，两个周期及旧纸面试单不会同时发起候选。

本轮 5 分钟未出现合格候选，10 分钟在完整留出日结算 49 笔并净亏。两档配置均标记为未达标。 [短周期历史回放和复现](validation/REPORT_NVDA_FAST_GUIDANCE.md)

## NVDA 15 分钟纸面试交易

在 **股票** 中打开 `NVDA-USDT-SWAP`。主图显示 15 分钟纸面候选及到期时间，**行情详情** 显示预估往返成本、净优势、历史留出结果及本机结算汇总。盘口及成交订阅预热后，冻结模型在每分钟的观察时点判断是否形成纸面候选。策略只维护一份纸面仓位。买入使用延迟后卖一，卖出使用延迟后买一，盘口要足够新鲜且一档数量须覆盖整笔。跨整点试单暂停，未能核实平仓的试单保留在账本中。

版本内的试单只使用公开行情和本地账本 `user://nvda_paper_ledger.jsonl`。前台页面关闭、行情断开或 Android 切到后台时会结束当前试单并记录原因。账本的模型版本便于对照历史测试。费率和手动反应时间采用历史回放中的假设值。具体账户费用可在 OKX 查阅。 [OKX 费用说明](https://www.okx.com/help/trading-fee-rules-faq)

本次留出只结算两笔，成本压力测试转亏，方向误差未稳定优于最新价基线。配置保留纸面模式并显示回测未通过。 [回测数据、结果与复现](validation/REPORT_NVDA_PILOT.md)

后续用完整的新日期比较了 5／10／15／30 分钟持仓、30／60 秒观察频率和放宽后的入场门槛。结果供纸面研究。 [频率、持仓与净收益对照](validation/REPORT_NVDA_FREQUENCY.md)

用同一行情适配器记录其他真实品种时，可以给录制脚本传入当前挂牌的期权合约代码。每条记录保留交易所时间和本机接收时间。

```bash
godot --headless --path market-tape --script res://validation/record_okx_pilot.gd -- \
  --symbol=NVDA-USDT-SWAP --symbol=ETH-USDT --seconds=60 --out=/tmp/okx-pilot-inputs
```

## CSV 回放

点击 **回放 → 打开 CSV**，或从命令行指定文件。每个文件存放一个标的。应用读取 UTF-8 CSV，将约 70% 的成交按时间先载入，再按选定倍速播放余下记录。每两笔之间的最长实际等待为两秒，图上保留原始成交时间。支持暂停、续播、重播，回放结束后可以用 **全部** 查看文件内的全部成交。

```bash
godot --path market-tape -- --csv=/path/to/BTC-USDT.csv
```

```csv
ts,price,size,side,id
1795531500000,186.40,100,buy,101
1795531501000,186.41,80,sell,102
1795531502000,186.42,50,unknown,103
```

`ts` 使用 Unix 毫秒，`price` 为成交价，`size` 为成交数量。`side` 支持 `buy/sell/unknown` 或 `1/-1/0`。`id` 为该标的内唯一的成交标识。文件可乱序，完全重复的记录只计一次，冲突 ID 会在回放前报错。已有的股票 CSV 也可继续回放。

## 模块与验证

`validation/direction_15m.py` 用独立留出数据比较 15 分钟方向候选与最新价基线，当前生产中线继续使用最新价。[15 分钟方向验证及复现](validation/REPORT_15M.md)

`data/feed.gd`、`data/demo_feed.gd`、`data/replay_feed.gd` 将来源统一为成交、报价和加载状态信号。`data/market_model.gd` 负责事件顺序、成交去重及更正、格点聚合、筹码权重和短期情景。`ui/tape_chart.gd` 通过 Godot `Control._draw()` 画出数据及指针图层，`ui/app.gd` 管理窗口、统计和交互。对接其他市场时，行情适配器沿用相同的成交和报价字段。

```bash
godot --headless --path market-tape --script res://tests/model_test.gd
godot --headless --path market-tape --script res://tests/feed_replay_test.gd
godot --headless --path market-tape --script res://tests/alpaca_feed_test.gd
godot --headless --path market-tape --script res://tests/trend_analysis_test.gd
godot --headless --path market-tape --script res://tests/instrument_catalog_test.gd
godot --headless --path market-tape --script res://tests/market_navigation_test.gd
```

导航集成测试支持重复传入 `--replay=/path/to/tape.csv` 和 `--live-okx=BTC-USDT`，分别检查真实逐笔回放和 OKX 主网。同一运行中传入 BTC、ETH 可验证先后切换。实测回放包含沪深、美股和 OKX 六个标的的 135,047 笔成交，也核对了交易对切换、盘口及历史回补。富途 OpenD 的真实账户连通性及权限需用实际账户验证。
