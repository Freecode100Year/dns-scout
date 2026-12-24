# DNS Scout for Omarchy

[中文](README.md) · **English** · [Español](README.es.md)

![DNS Scout with sample data](screenshot-en.png)

Open it and it does the rest: finds your country from your IP, gets that country's public DNS servers, times them
from your computer, and applies the two fastest over IPv4 plus Google's public IPv6 pair. Each one's delay is shown
in milliseconds. **Optimize again** repeats it, and every run applies its result.

Switch between **中文 / English / Español** at the top right. The choice is remembered; until you make one, the app
follows Omarchy's language.

## Install

Download `dns-scout-*-x86_64.pkg.tar.zst` from [Releases](https://github.com/Freecode100Year/dns-scout/releases), then:

    sudo pacman -U dns-scout-*-x86_64.pkg.tar.zst

Or build it:

    git clone https://github.com/Freecode100Year/dns-scout.git
    cd dns-scout/omarchy/packaging && makepkg -si

Find it as DNS Scout in the app launcher (Super + Space). Changing the system DNS asks for your password, unless
sudo is set up not to. Before uninstalling with `sudo pacman -R dns-scout`, choose **Restore previous DNS**.

## Shortcuts

| Key | Action |
| --- | --- |
| Space | Optimize again |
| R | Restore previous DNS |
| L | Switch language |
| ? | Show or hide the shortcuts |
| Q | Quit |

## How it chooses

1. Country: asks Cloudflare, country.is, then ipwho.is. On a VPN, it finds the VPN's country.
2. List: every server [public-dns.info](https://public-dns.info/) knows is built in (9033 addresses, 155 country and
   region codes). Online, only your country's list is updated: new addresses are added and none removed. Servers
   with at least 90% reliability over IPv4 are tested.
3. Timing: one query to each, three more to the fastest 80, then twelve to the best 16. The median counts, and at
   least 90% must be answered. The wait adapts to your connection (0.8 to 3 seconds), and where the connection itself
   loses packets the 90% is relaxed, to 50% at the lowest.
4. Honesty: servers that invent addresses or forge known ones are out, however fast.
5. If fewer than two of the 16 pass, the next 16 and well-known global servers are tested. Where a country has too few, Cloudflare, Google, Quad9, OpenDNS, AliDNS, and DNSPod fill in.

## What it changes

Only `/etc/systemd/resolved.conf.d/90-dns-scout.conf`, and `/etc/NetworkManager/conf.d/90-dns-scout.conf` if you have
used `omarchy dns`. Restoring deletes both. If names stop resolving after a change, the previous DNS comes back by itself.

- The chosen servers' operators can see the names you look up. The checks are no guarantee of privacy.
- Queries are plain UDP: DNS over TLS is turned off, since many public servers lack it.
- The router's DNS is no longer used. If a hotel's sign-in page or a local name won't open, restore first.
- `omarchy dns` has no effect until you restore.
- Some public servers filter content. If a site is blocked, optimize again.

MIT license. The changelog is in the [Chinese README](README.md#更新记录).
