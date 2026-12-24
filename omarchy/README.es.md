# DNS Scout para Omarchy

[中文](README.md) · [English](README.en.md) · **Español**

![DNS Scout con datos de ejemplo](screenshot-es.png)

Ábrelo y hace el resto: detecta tu país a partir de tu IP, obtiene los DNS públicos de ese país, mide su velocidad
desde tu equipo y aplica los dos más rápidos por IPv4 junto con los DNS públicos IPv6 de Google. Muestra la latencia
de cada uno en milisegundos. **Optimizar de nuevo** repite el proceso, y cada vez se aplica el resultado.

Cambia entre **中文 / English / Español** arriba a la derecha. La elección se recuerda; hasta que elijas, la
aplicación usa el idioma de Omarchy.

## Instalación

Descarga `dns-scout-*-x86_64.pkg.tar.zst` desde [Releases](https://github.com/Freecode100Year/dns-scout/releases) y ejecuta:

    sudo pacman -U dns-scout-*-x86_64.pkg.tar.zst

O compílalo:

    git clone https://github.com/Freecode100Year/dns-scout.git
    cd dns-scout/omarchy/packaging && makepkg -si

Búscalo como DNS Scout en el lanzador (Super + Space). Cambiar el DNS del sistema pide tu contraseña, salvo que sudo
esté configurado para no pedirla. Antes de desinstalar con `sudo pacman -R dns-scout`, pulsa **Restaurar DNS anterior**.

## Atajos

| Tecla | Acción |
| --- | --- |
| Space | Optimizar de nuevo |
| R | Restaurar DNS anterior |
| L | Cambiar idioma |
| ? | Mostrar u ocultar los atajos |
| Q | Salir |

## Cómo elige

1. País: consulta a Cloudflare, country.is y después ipwho.is. Con una VPN, detecta el país de la VPN.
2. Lista: incluye todos los servidores que conoce [public-dns.info](https://public-dns.info/) (9033 direcciones, 155
   códigos de país o región). Con conexión solo se actualiza la lista de tu país: se añaden direcciones nuevas y no
   se elimina ninguna. Se prueban los servidores IPv4 con al menos un 90 % de fiabilidad.
3. Medición: una consulta a cada uno, tres más a los 80 más rápidos y doce a los 16 mejores. Cuenta la mediana, y
   deben responder al menos el 90 %. La espera se adapta a tu conexión (de 0,8 a 3 segundos) y, si la propia conexión
   pierde paquetes, ese 90 % se relaja hasta un mínimo del 50 %.
4. Honestidad: se descartan los servidores que inventan direcciones o falsifican las conocidas, por rápidos que sean.
5. Si pasan menos de dos de los 16, se prueban los 16 siguientes y servidores globales conocidos. Si un país tiene muy pocos, se completan con Cloudflare, Google, Quad9, OpenDNS, AliDNS y DNSPod.

## Qué cambia en el sistema

Solo `/etc/systemd/resolved.conf.d/90-dns-scout.conf`, y `/etc/NetworkManager/conf.d/90-dns-scout.conf` si has usado
`omarchy dns`. Restaurar elimina ambos. Si los nombres dejan de resolverse tras un cambio, vuelve solo el DNS anterior.

- Los operadores de los servidores elegidos pueden ver los nombres que consultas. Las comprobaciones no garantizan la privacidad.
- Las consultas van por UDP sin cifrar: se desactiva DNS over TLS, porque muchos servidores públicos no lo admiten.
- Deja de usarse el DNS del router. Si no se abre la página de acceso de un hotel o un nombre local, restaura primero.
- `omarchy dns` no tiene efecto hasta que restaures.
- Algunos servidores públicos filtran contenido. Si un sitio aparece bloqueado, optimiza de nuevo.

Licencia MIT. El registro de cambios está en el [README en chino](README.md#更新记录).
