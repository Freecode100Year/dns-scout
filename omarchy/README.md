# DNS 优选（Omarchy 版）

**中文** · [English](README.en.md) · [Español](README.es.md)

![DNS 优选界面（示例数据）](screenshot.png)

打开就自动完成：按本机 IP 识别所在国家 → 获取该国公共 DNS → 在本机测速 → 应用最快的 2 个 IPv4 DNS，
外加 Google 公共 IPv6 DNS。界面显示每个 DNS 的延迟（ms），点「重新优选」再来一次，每次优选完都自动应用。

界面右上角可切换 **中文 / English / Español**，立即生效并记住选择；第一次打开跟随 Omarchy 的系统语言。

## 安装

从 [Releases](https://github.com/Freecode100Year/dns-scout/releases) 下载 `dns-scout-*-x86_64.pkg.tar.zst`，然后：

    sudo pacman -U dns-scout-*-x86_64.pkg.tar.zst

或从源码构建：

    git clone https://github.com/Freecode100Year/dns-scout.git
    cd dns-scout/omarchy/packaging && makepkg -si

在应用启动器（Super + Space）里搜索「DNS 优选」。更改系统 DNS 需要管理员权限，会弹出密码框；
已为 sudo 开启免密的系统不会弹出。

卸载前先点「恢复原设置」，再执行 `sudo pacman -R dns-scout`。

## 快捷键

| 按键 | 作用 |
| --- | --- |
| Space | 重新优选 |
| R | 恢复原设置 |
| L | 切换语言 |
| ? | 显示或隐藏快捷键 |
| Q | 退出 |

## 怎么选

1. 国家：依次询问 Cloudflare、country.is、ipwho.is，哪个先答用哪个。使用 VPN 时识别到的是 VPN 出口所在国家。
2. 列表：[public-dns.info](https://public-dns.info/) 收录的全球公共 DNS 已全部内置（9033 个 IP，155 个国家/地区代码）。
   联网时只更新所在国的列表：新 IP 加入，已有的不删除，存放在 `~/.local/share/dns-scout/`。该网站无法访问时直接用内置列表。
   参与测速的是其中可靠度不低于 90% 的 IPv4 服务器。
3. 测速：先给每台发一次查询，最快的 80 台再测 3 次，前 16 台各测 12 次，取中位数，成功率须达到 90%。
   等待时间按线路当前延迟自动调整（0.8～3 秒）；线路本身丢包时，成功率要求相应放宽，最低 50%。
4. 防劫持：给不存在的域名编造地址，或伪造已知域名结果的服务器一律淘汰，再快也不用。
5. 前 16 台中合格的不足两台时，接着测后面的 16 台和知名公共 DNS。该国可用服务器太少时，用 Cloudflare、Google、Quad9、OpenDNS、AliDNS、DNSPod 补足。

在同一 IP 下再次优选只复测上次最快的一批，避免反复给网络加压。重新打开应用会做完整测试。

## 对系统的改动

只写入 `/etc/systemd/resolved.conf.d/90-dns-scout.conf`。如果用过 `omarchy dns` 选择提供商，
还会写入 `/etc/NetworkManager/conf.d/90-dns-scout.conf`，使两边一致。「恢复原设置」就是删除这两个文件。
应用后会立即验证域名解析，失败则自动回到之前的 DNS。

请注意：

- 所有查询都会发给选出的服务器，运营者能看到你查询的域名。列表来自公开收集，防劫持检查不等于隐私担保。
- 查询为普通 UDP，不加密：应用后 DNS over TLS 会关闭，因为很多公共 DNS 不支持。
- 应用后不再使用路由器下发的 DNS。酒店等需要网页登录的 Wi-Fi 如果打不开登录页，或局域网名称无法解析，请先点「恢复原设置」。
- 在它之后再用 `omarchy dns` 切换提供商不会生效，需要先恢复原设置。
- 有些公共 DNS 自带内容过滤，可能屏蔽部分网站，遇到时重新优选即可。

## 开发

    bin/build   # 构建
    bin/test    # 构建并离屏运行全部测试，不改动系统 DNS
    bin/update-nameservers  # 重新下载全球 DNS 列表到 data/nameservers.json

C++ / Qt Quick，跟随 Omarchy 的主题。MIT 许可。

## 更新记录

### 1.2.1

- 修复网络繁忙（例如正在下载）或延迟较高时，误报“无响应”“合格的服务器不足两台”的问题：等待时间改为随线路延迟调整。
- 线路本身丢包时，不再因此淘汰所有服务器。
- 第一批合格的不足两台时，自动补测后面的服务器和知名公共 DNS。

### 1.2.0

- 可在界面上切换中文、英文、西班牙语，并记住选择。
- 说明文档提供三种语言。

### 1.1.0

- 内置全球公共 DNS 列表，共 9033 个 IP（`data/nameservers.json`）。
- 联网时只更新所在国的列表，只增加 IP，不删除已有的。
- 界面显示本次新增的 IP 数。

### 1.0.0

- 首个 Omarchy 版本。
