# DNS 优选（网页版）/ DNS Scout for the web

<https://freecode100year.github.io/dns-scout/>

**中文** · [English](#english) · [Español](#español)

手机打开网页就自动完成：按本机 IP 识别所在国家 → 测试该国的公共 DNS → 选出最快的 2 个 IPv4 和 2 个 IPv6，
每个地址旁有“复制”按钮。备用优先选另一家运营商的；该国可测的不足 2 个时，用全球公共 DNS 补足。
没有服务器端，测速全部在你的手机上进行，网页不收集数据。

- **国家**：依次询问 Cloudflare、country.is、ipwho.is，它们会看到你的 IP。使用 VPN 时识别到的是 VPN 出口所在国家。
  网址后加 `?country=DE` 可以改测指定国家。
- **能测哪些**：浏览器不能发送普通 DNS（UDP 53）查询。
  - 提供 HTTPS 查询的 39 个地址（含 12 个美国 IPv6）直接用 DNS 查询测速。
  - 其余 889 个地址（86 个国家/地区，其中 53 个 IPv6）事先核查过能正确解析、不伪造结果，网页再根据它们拒绝 HTTPS 连接的快慢
    推算网络延迟。这是到服务器的往返时间，不是一次 DNS 查询的时间。不理会 HTTPS 连接的服务器无法这样测，请用 Omarchy 版。
- **怎么选**：每台先测 1 次，本国支持 HTTPS 查询的全部进入决赛，再加 IPv4、IPv6 各取本国其他最快的 6 台、
  别国最快的 3 台，一起测 7 轮，每轮打乱顺序，
  取较快四分之一处的延迟（避开网络拥堵造成的抖动），最多允许失败 1 次。
- **怎么用到手机上**：网页无权更改系统 DNS。普通 DNS 地址可填到某个 Wi-Fi 的 DNS 设置里。移动网络只支持加密 DNS：iPhone 下载描述文件并安装；安卓把主机名粘贴到“私人 DNS”。
  使用的是实测最快的加密 DNS 提供商，本国的优先。

## English

Open the page on your phone. It finds the country of your IP address, tests that country's public DNS servers and picks the
two fastest IPv4 and two fastest IPv6 ones, each with a Copy button. Well-known global servers fill the gaps. Add `?country=DE` to test another country.

Browsers can't send plain DNS packets. 39 addresses (12 of them US IPv6) are timed with real DNS over HTTPS queries. Another 889, in 86 countries,
were checked beforehand to resolve honestly and are timed by how soon they turn away an HTTPS connection: a network round trip, not a DNS query.
The country lookup shows your IP to Cloudflare, or to country.is or ipwho.is if that fails.
A page can't change the system DNS: install the profile it offers on an iPhone, or paste the hostname into Private DNS on Android.

## Español

Abre la página en el teléfono. Identifica el país de tu IP, prueba sus DNS públicos y elige los dos IPv4 y los dos IPv6 más rápidos,
cada uno con un botón Copiar. Los DNS globales conocidos cubren lo que falte. Añade `?country=DE` para probar otro país.

Los navegadores no pueden enviar DNS normal. 39 direcciones (12 de ellas IPv6 de EE. UU.) se miden con consultas reales de DNS sobre HTTPS. Otras 889, en 86 países,
se comprobaron antes y se miden por lo que tardan en rechazar una conexión HTTPS: un viaje de ida y vuelta en la red, no una consulta DNS.
Para identificar el país, Cloudflare (o, si falla, country.is o ipwho.is) ve tu IP.
Una página no puede cambiar el DNS del sistema: instala el perfil en el iPhone o pega el nombre de host en «DNS privado» en Android.

## 开发 / Development

    python3 -m http.server -d web        # http://localhost:8000
    node --test web/tests/*.test.js
    web/bin/check-servers                # 逐个核查 servers.json 中的地址，需要 IPv6
    web/bin/update-countries             # 重新核查并生成各国列表 countries/，约 1 分钟，需要 IPv6
    web/bin/build-profiles               # 改过 servers.json 后重新生成 iPhone 描述文件

推送到 main 后由 GitHub Actions 自动测试并发布。
