# 15 分钟方向验证

**当前结论**。最新价继续作为生产图表的中线。OKX 留出集出现了小幅方向识别能力，但 BTC-USDT 和 ETH-USDT 的价格误差均未优于最新价基线。A 股和美股样本也未达到稳定发布条件。

## 数据与结果

OKX 官方现货成交档覆盖两个交易对 61 个档案日期，合计 53,065,277 笔真实成交。5 秒分组保存最后一笔真实成交的时间和价格，保留组内买卖方向成交额和笔数，共 1,950,429 个有成交的组。档案在 UTC+8 日界线切分，本报告日期均按档案日期。6 月 1–20 日训练，6 月 21–30 日选型，10 月 1–31 日作为独立留出。训练与选型合计 32,441,859 笔，留出 20,623,418 笔。 [OKX 官方历史数据](https://www.okx.com/historical-data)

| 留出数据 | 预测次数 | 最新价 MAE（基点） | 候选 MAE（基点） | 方向平衡准确率 |
| --- | ---: | ---: | ---: | ---: |
| OKX 两交易对合计 | 5,231 | 13.585 | 13.597 | 51.34% |
| OKX BTC-USDT | 2,676 | 11.575 | 11.579 | 51.95% |
| OKX ETH-USDT | 2,555 | 15.691 | 15.711 | 50.70% |
| A 股六标的合计 | 486 | 38.186 | 38.183 | 49.97% |
| A 股 000651.SZ、001896.SZ 合计 | 162 | 43.507 | 43.463 | 50.00% |
| Kibot WDC | 194 | 47.493 | 47.452 | 48.45% |

OKX 候选在 6 月选型段的 MAE 比基线低 0.047 基点。10 月前半段的 MAE 反而高 0.045，后半段低 0.022，合计高 0.012。按档案日分块重采样后，MAE 改善的 95% 区间为 -0.043 至 +0.017 基点，方向平衡准确率的 95% 区间为 50.17% 至 52.58%。

A 股复核使用 AShareTickData 发布的沪深六标的逐笔数据，覆盖 2026 年 5 月 6–29 日的 18 个交易日。源成交文件的全部 29 个 Parquet 行组均已解析，保留连续交易阶段的 24,401,319 笔真实成交，排除撤单。5 月 6–13 日训练，14–18 日选型，19–29 日的 11,889,842 笔作为留出。六标的候选的 MAE 改善仅为 0.0035 基点，95% 区间为 -0.451 至 +0.436 基点。方向平衡准确率的 95% 区间为 47.89% 至 52.31%。独立拟合两个完整深交所标的时，候选在 162 个留出观察时点全部看跌，方向平衡准确率为 50%。A 股留出有九个有效交易日。 [AShareTickData 数据及字段](https://huggingface.co/datasets/cooronxon/AShareTickData)

美股复核沿用上一轮 Kibot 的 IVE、WDC 真实数据，共 19 个交易日和 873,114 笔。沿用统一的连续成交过滤后，只有 WDC 在 15 分钟留出中产生有效预测。其 MAE 改善区间跨零，方向平衡准确率低于 50%。这个子样本与上一轮 5 分钟步长的区间校准回测口径不同。 [Kibot 样本说明](https://www.kibot.com/free-historical-intraday-data.html)

## 方法

- 模型测试了两种受正则约束的方案。岭回归估计未来 15 分钟变动幅度，逻辑回归估计上涨或下跌并把方向置信度映射为价格变动。输入比较纯价格和价格加主动买卖成交额两种配置，各测试两个正则强度。候选仅凭选型段的误差和方向表现确定。
- 使用观察时点之前最近 30 分钟的已发生数据。预测目标在最后一笔实际成交之后 15 分钟，按目标时点或之前最后一笔真实成交评分。观察和目标均要求最近成交不超过 10 秒。特征到目标之间出现超过 45 秒成交断档的样本不评分，同一档案日内构建样本。选型与留出每 15 分钟取一个观察时点。
- 点误差和最新价基线在完全相同的观察时点评分。基线没有涨跌方向，候选的方向平衡准确率单独计算为上涨命中率和下跌命中率的平均值，实际持平的样本不参与方向计分。MAE 改善定义为基线 MAE 减候选 MAE，并按日分块重采样。
- 方向中线的发布条件包括至少两个标的各有 15 个有效留出日、选型段和两个时间半段均支持候选、各标的各自改善，以及按日分块计算的 MAE 改善和方向准确率区间下界分别超过 0 和 50%。这次留出结果未通过发布条件。

## 复现

运行环境需要 Python 和 NumPy。先从 OKX 历史成交下载两个交易对 2026 年 6 月和 10 月的现货交易 ZIP。日度 ZIP 链接可从官方历史市场数据接口获取。转换脚本保存每个源档案的 SHA-256 及实际成交行数。 [OKX 历史行情下载接口](https://www.okx.com/docs-v5/en/#public-data-rest-api-get-historical-market-data)

```bash
python3 market-tape/validation/normalize_okx_direction.py /path/to/okx/*.zip --out /tmp/okx-direction
python3 market-tape/validation/direction_15m.py \
  --series 'OKX:BTC-USDT=/tmp/okx-direction/BTC-USDT_*.csv' \
  --series 'OKX:ETH-USDT=/tmp/okx-direction/ETH-USDT_*.csv' \
  --train-through 2026-06-20 --select-through 2026-06-30 \
  --test-from 2026-10-01 --test-through 2026-10-31 --output /tmp/okx-15m.json
python3 market-tape/validation/test_direction_15m.py
```

A 股复核使用来源的 `TickData/Transaction.parquet`。其发布文件 SHA-256 为 `e4ad4ad45b4dd2b23d19f1158cd859ba91400aefdc724eb1d3f96f46d3f3e43b`。转换依赖 Polars，使用发布方的完整文件可重新生成六个标的的样本。

```bash
python3 market-tape/validation/normalize_ashare_direction.py /path/to/Transaction.parquet --out /tmp/ashare-direction
ashare=()
for symbol in 000651.XSHE 001896.XSHE 300274.XSHE 600410.XSHG 600900.XSHG 601899.XSHG; do
  ashare+=("--series=$symbol=/tmp/ashare-direction/${symbol}_*.csv")
done
python3 market-tape/validation/direction_15m.py \
  "${ashare[@]}" \
  --train-through 2026-05-13 --select-through 2026-05-18 \
  --test-from 2026-05-19 --test-through 2026-05-29 --output /tmp/ashare-15m.json
```
