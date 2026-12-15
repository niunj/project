# OKX 公开行情中转

中转程序运行在能访问 OKX 全球公开接口、也能被手机连接的自有主机上。它转发公开现货、永续、交割和期权目录、合约规格、近期和历史成交、买一卖一与实时逐笔。买卖、账户和私有行情接口均不在中转范围内。

## 启动

需要 Python 3.10 或更新版本。从项目根目录运行以下命令。

```bash
python3 -m venv .venv-okx-relay
. .venv-okx-relay/bin/activate
python -m pip install 'aiohttp>=3.14.1,<4'
python market-tape/tools/okx_relay.py
```

默认只在本机的 `127.0.0.1:8787` 上提供 HTTP。可先验证公开 REST 是否正常。

```bash
curl -fsS http://127.0.0.1:8787/api/v5/public/time
```

手机使用 HTTPS。通过同机 HTTPS 反向代理对外提供服务时，将根路径和 WebSocket 升级请求转发到 `127.0.0.1:8787`。中转也可直接启用 TLS。

```bash
python market-tape/tools/okx_relay.py --host 0.0.0.0 --port 8787 \
  --cert /path/to/fullchain.pem --key /path/to/privkey.pem
```

在手机应用的网络设置中填写主机名和端口，例如 `https://relay.example.com:8787`。证书须受手机信任，并匹配所填主机名。地址只填到主机和端口。

## 数据范围

- REST 只接受公开时间、应用所需的交易品种、单交易对报价以及历史和近期逐笔成交查询。
- 每条 WebSocket 连接只接受一个标的。公开连接支持 `bbo-tbt` 和单合约的 `option-trades`，业务连接使用 `trades-all`。切换标的时由应用重连。
- 服务固定使用 `openapi.okx.com` 和 `ws.okx.com`，校验上游 TLS，并拒绝重定向。连接数、请求频率和响应大小均有限制。
