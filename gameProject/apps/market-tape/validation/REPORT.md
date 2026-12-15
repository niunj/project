# 真实逐笔成交走步验证

新版以最新成交价作为未来情景的基准路径，用近期波动和历史误差校准上下沿。买卖压力继续显示在成交图中。开发集里的主动买卖压力外推，以及向近八秒成交量加权均价回归的修正，都没有在三个时长和两个标的上稳定改善最新价基线。

## 留出结果

使用未参与调参的 **2026-11-23 至 12-04** 九个交易日，共有 IVE 的 22,395 笔和 WDC 的 371,614 笔成交。下表以两种模型都能出预测的相同观察时点评分。MAE、RMSE 和宽度以预测起点成交价的基点计，1 基点等于 0.01%。最新价基线与新版中线相同。覆盖率比较该时长的一个到期价格与预测区间。

| 时长 | 配对样本 | MAE 旧 → 新 | RMSE 旧 → 新 | 覆盖率 旧 → 新 | 平均宽度 旧 → 新 | 区间分数 旧 → 新 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 分钟 | 706 | 14.71 → 14.52 | 21.89 → 21.68 | 76.06% → 80.88% | 41.54 → 46.05 | 69.92 → 69.43 |
| 5 分钟 | 675 | 30.00 → 29.64 | 41.99 → 41.58 | 78.07% → 79.70% | 94.32 → 95.88 | 136.80 → 135.67 |
| 15 分钟 | 639 | 49.94 → 49.60 | 69.12 → 68.88 | 79.97% → 81.38% | 168.37 → 172.39 | 225.78 → 225.96 |

区间分数采用 80% 目标的 Winkler 分数，区间更宽或实际价格离区间更远都会增加分数。15 分钟区间更宽，覆盖有所提高，区间分数略差。1、5、15 分钟分别有 774、693、651 个可评分的目标，其中两版共同发出预测的比例为 91.2%、97.4%、98.2%。留出集同时输入实际可用的报价后，新版覆盖率分别为 82.44%、82.67%、86.23%，平均宽度为 51.79、108.00、194.15 基点。该分支受成交前价差下限影响，中线不变。

### 外部样本

冻结同一组参数后，用 2012-06-21 的 LOBSTER 样本再验证。覆盖 AAPL、AMZN、GOOG、INTC、MSFT 当天在 Nasdaq 的 123,984 笔可见或隐藏订单成交。此次为不同来源、不同标的的单日检验。

| 时长 | 配对样本 | MAE 旧 → 新 | 覆盖率 旧 → 新 | 平均宽度 旧 → 新 |
| --- | ---: | ---: | ---: | ---: |
| 1 分钟 | 183 | 5.36 → 4.85 | 77.60% → 83.06% | 16.51 → 18.09 |
| 5 分钟 | 152 | 11.18 → 10.50 | 80.92% → 85.53% | 36.37 → 36.98 |
| 15 分钟 | 111 | 16.39 → 16.87 | 82.88% → 81.08% | 60.88 → 61.86 |

两组数据支持去掉固定方向外推，15 分钟的点误差表现有分化。图上 80% 是历史校准的单时点覆盖目标。全路径覆盖、其他市场和实盘时段的表现仍需独立验证。5 分钟步长下的 15 分钟预测窗口彼此有重叠，这些数字是样本上的实际误差与覆盖率。

## 验证方法

1. Kibot 数据包含 IVE 和 WDC 的实际成交与成交时买卖报价，时间戳精确到秒，价格经过数据商的拆股与分红调整。较早的 2026-11-09 至 11-20 十个交易日用于开发，共 479,105 笔成交。较晚的九日只用于验证。LOBSTER 源自 Nasdaq 历史 TotalView-ITCH，转换时仅保留事件类型 4、5，并将静态挂单方向反转为主动成交方向。报价作为可选旁路文件。
2. Godot 回测器直接调用生产模型。每个交易日或超过 45 秒的成交断点开启新段，每隔 5 分钟设一个观察时点，只把时间戳不晚于该时点的成交与可选报价传给模型。秒级数据在相同时间戳使用文件顺序。目标是最后一笔已知成交的 1、5 或 15 分钟后，在目标时点或之前最近一笔实际成交。观察时点和目标时点均要求最近成交在 10 秒内，且预测和目标在同一连续段内。
3. 开发集上，原模型在 1、5、15 分钟的 MAE 分别为 15.39、31.40、57.78 基点，最新价基线为 15.25、31.20、57.67。向近期均价回归的原型分别为 15.23、31.25、57.63，改善幅度小且不一致。新版保留最新价作为中线。
4. 使用最近成交构建 5 秒成交量加权价，用 5 秒和 20 秒对数变动的均方生成波动尺度。样本足够时，两个方差的权重分别为 40% 和 60%。用开发集标准化绝对对数误差的经验 80% 分位校准 1、5、15 分钟端点，倍率分别为 1.40568、1.28733、1.29628，配对样本数为 838、782、725。图上按时间平方根插值连接端点。样本稀疏、成交断档或实时数据过旧时暂停绘制。

[Kibot 逐笔样本及字段说明](https://www.kibot.com/free-historical-intraday-data.html) · [LOBSTER 样本下载](https://php.lobsterdata.com/info/DataSamples.php) · [LOBSTER 消息字段](https://php.lobsterdata.com/info/DataStructure.php) · [时间序列走步验证](https://otexts.com/fpp3/tscv.html)

## 复现

从项目上级目录运行。Kibot 下载样本滚动更新。复现上述数字需要相同的原始文件，或同一日期范围的同源历史导出。验证用的原始数据未加入项目。

| 原始文件 | SHA-256 |
| --- | --- |
| `IVE_kibot.csv` | `17b599acdcf0452264ede0fa13fba63ef51ce9d30d2710462a2da78bd8ac9afb` |
| `WDC_kibot.csv` | `829b7f83d1eaffa3c1c28cd770f7551fbb9ea5280b1facf574a945b8e8d7fe9c` |

```bash
python3 market-tape/validation/normalize_samples.py kibot IVE_kibot.csv --symbol IVE --out /tmp/normalized
python3 market-tape/validation/normalize_samples.py kibot WDC_kibot.csv --symbol WDC --out /tmp/normalized
python3 market-tape/validation/normalize_samples.py lobster AAPL.zip AMZN.zip GOOG.zip INTC.zip MSFT.zip --out /tmp/normalized

kibot=()
for path in /tmp/normalized/{IVE,WDC}_????-??-??.csv; do
  kibot+=("--input=$path")
done
godot --headless --path market-tape --script res://validation/walk_forward.gd -- \
  "${kibot[@]}" --from-day=2026-11-23 --through-day=2026-12-04 \
  --methods=forecast,forecast_legacy --quotes=none --shared-path=true \
  --stride-seconds=300 --target-age-seconds=10 \
  --summary=/tmp/holdout.json --observations=/tmp/holdout.csv
python3 market-tape/validation/summarize_walk_forward.py /tmp/holdout.csv --pooled-only
```

将报价开关切为 `--quotes=required` 可验证有报价的分支。要重新计算校准因子，同一批输入使用 `--methods=forecast_uncalibrated` 跑完整日期，再按下列开发与留出划分汇总，参数只由开发数据决定。用 LOBSTER 运行同一回测时，输入五个 2012-06-21 成交文件，去掉日期过滤。

```bash
python3 market-tape/validation/summarize_walk_forward.py /tmp/raw-band.csv \
  --development '*/2026-11-0[9]' --development '*/2026-11-1?' \
  --development '*/2026-11-20' --holdout '*/2026-11-2[3-7]' \
  --holdout '*/2026-11-30' --holdout '*/2026-12-0[1-4]' \
  --calibrate forecast_uncalibrated --pooled-only
```
