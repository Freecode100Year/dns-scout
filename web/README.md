# DNS 优选（网页版）/ DNS Scout for the web

<https://freecode100year.github.io/dns-scout/>

**中文** · [English](#english) · [Español](#español)

手机打开网页就自动测速，选出当前网络下最快的 2 个 IPv4 DNS 和 2 个 IPv6 DNS；备用优先选另一家运营商的。
没有服务器端，测速全部在你的手机上进行，网页不收集数据。

- **能测哪些**：浏览器不能发送普通 DNS（UDP 53）查询，只能通过 HTTPS 查询。所以只收录在 IP 地址上直接提供
  HTTPS 查询、证书有效的服务器，共 39 个地址，其中 12 个是美国运营或在美国注册的 IPv6 地址
  （Cloudflare、Google、Quad9、Cisco OpenDNS）。各国运营商的普通 DNS 请用 Omarchy 版测。
- **怎么选**：先建立连接（不计时），再测 7 轮，每轮打乱顺序、每台各测一次，取较快四分之一处的延迟（避开网络拥堵造成的抖动），最多允许失败 1 次。
- **怎么用到手机上**：网页无权更改系统 DNS。iPhone 下载描述文件并安装；安卓把主机名粘贴到“私人 DNS”。
  两者都是加密 DNS，使用的是 IPv4 首选的运营商。

## English

Open the page on your phone and it finds the two fastest IPv4 and two fastest IPv6 DNS servers for your current network.
Everything is measured on your phone; the page collects nothing. Browsers can't send plain DNS packets, so it only covers
the 39 addresses that answer DNS over HTTPS at their own IP with a valid certificate, 12 of them US IPv6 addresses.
A page can't change the system DNS: install the profile it offers on an iPhone, or paste the hostname into Private DNS on Android.

## Español

Abre la página en el teléfono y encontrará los dos DNS IPv4 y los dos IPv6 más rápidos para tu red actual.
Todo se mide en el teléfono y la página no recoge datos. Los navegadores no pueden enviar DNS normal, así que solo incluye
las 39 direcciones que responden DNS sobre HTTPS en su propia IP con un certificado válido, 12 de ellas IPv6 de EE. UU.
Una página no puede cambiar el DNS del sistema: instala el perfil en el iPhone o pega el nombre de host en «DNS privado» en Android.

## 开发 / Development

    python3 -m http.server -d web        # http://localhost:8000
    node --test web/tests/*.test.js
    web/bin/check-servers                # 逐个核查 servers.json 中的地址，需要 IPv6
    web/bin/build-profiles               # 改过 servers.json 后重新生成 iPhone 描述文件

推送到 main 后由 GitHub Actions 自动测试并发布。
