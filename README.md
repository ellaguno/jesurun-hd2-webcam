# Jesurun HD2 → webcam USB y cámara WiFi

Firmware libre para revivir la vieja "cámara Jesurun" (en realidad un mini PC Android
con cámara, placa **HD2**, SoC **Allwinner A10**, sensor **Samsung S5K4EC** de 5 MP) y
convertirla en una **webcam USB estándar (UVC)** que funciona sin drivers en Linux, Windows
y macOS, además de cámara WiFi con panel web y grabación tipo cámara de vigilancia.

> *English summary:* open firmware that turns an old Allwinner A10 "HD2" Android camera box
> (Samsung S5K4EC 5 MP sensor) into a driverless USB UVC webcam with MJPEG up to 720p, plus
> WiFi streaming, a web control panel, motion recording to microSD, logo overlay and WiFi
> provisioning from a phone's "share WiFi" QR code. Mainline Linux 6.12 + U-Boot 2025.01,
> boots from microSD, the internal NAND is left untouched. Docs are in Spanish.

## Qué hace

- **Webcam USB (UVC)** por el mini-USB, con un solo cable (también lo alimenta):
  MJPEG 640x480@30 y 1280x720@20, YUYV y NV12. Controles estándar: brillo, contraste,
  saturación, nitidez, balance de blancos, enfoque automático, antiparpadeo 50/60 Hz.
- **Consola serie USB** (ACM) para diagnóstico.
- **WiFi** (RTL8188EUS 2.4 GHz):
  - Video MJPEG por red: `http://<ip>:8080/` (`/stream`, `/snapshot.jpg`).
  - **Panel web** `http://<ip>/`: imagen y color, calibración de blanco, WiFi, zona horaria,
    grabación, logo, contraseña opcional, reinicio.
  - **Configurar la red con un QR**: muestra a la cámara el código "compartir WiFi" del teléfono
    (los primeros 10 min sin red, o desde el botón del panel).
  - Actualizar el sistema por red (`tools/camupdate.sh`).
- **Grabación en la microSD**: clips AVI MJPEG cortos, continuos o por movimiento, con rotación
  automática; visor web con línea de tiempo, miniaturas y reproductor (`/cgi-bin/rec`).
- **Logo** PNG con transparencia sobre el video (USB, red y grabaciones).
- Webcam virtual por WiFi en la PC (`tools/webcam-wifi.sh`, v4l2loopback).

Arranca solo desde la microSD en ~15 s. La NAND interna (Android original) no se modifica.

## Hardware

| Pieza | Detalle |
|---|---|
| SoC | Allwinner A10 (Cortex-A8 1 GHz), 1 GB DDR3 |
| PMIC | X-Powers AXP209 |
| Sensor | Samsung S5K4EC 5 MP con ISP y autoenfoque, bus paralelo 8 bits a CSI0, I2C1 0x3C |
| WiFi | Realtek RTL8188EUS (USB interno) |
| USB | mini-USB OTG (modo periférico) |
| Almacenamiento | NAND Hynix 8 GB (no se usa) + ranura microSD |

Si tu aparato es otro clon "HD2"/A10 con cámara, puede que funcione igual o con cambios
en el device tree (`kernel/patches/0007-*`).

## Instalación rápida (binarios)

1. Descarga los archivos de la última [Release](../../releases) y ponlos en `boot/` y `u-boot/`
   de este repositorio (o compílalos, ver abajo).
2. Inserta una microSD (≥1 GB; **se borra por completo**) y graba:
   ```bash
   sudo ./crear-microsd.sh /dev/sdX
   ```
3. Opcional: copia `config-ejemplo/wifi.conf` a la raíz de la microSD con tu red.
4. Pon la microSD en la cámara y conéctala a la PC por el mini-USB. En ~15 s aparece
   como **"Jesurun HD2 Camera"** en Cheese, OBS, Zoom, Meet, etc.

Si la placa se reinicia en puertos USB débiles, usa un hub con alimentación o baja `CPU_MAX`
en el panel.

## Compilar desde fuentes

```bash
sudo apt install gcc-arm-linux-gnueabihf make bc bison flex libssl-dev cmake ninja-build nasm swig python3-dev python3-setuptools u-boot-tools device-tree-compiler cpio curl git
```

```bash
./build.sh
```

`build.sh` descarga Linux 6.12.117, U-Boot 2025.01, libjpeg-turbo, BusyBox, wpa_supplicant,
tinyalsa, quirc, stb_image y el firmware del WiFi; aplica los parches y genera
`boot/{zImage-hd2,hd2.dtb,uInitrd-hd2,hd2boot.scr}` y `u-boot/u-boot-hd2-vbus.bin`.
Se puede correr por etapas: `./build.sh kernel uboot libs apps rootfs`.

## Estructura

| Carpeta | Contenido |
|---|---|
| `kernel/patches/` | Driver S5K4EC nuevo, mejoras a sun4i-csi (NV12/YUYV, caché), FIFOs de musb para UVC, modo bulk opcional en f_uvc, sun4i-dma, códec, device tree de la placa |
| `kernel/config-*` | Configuración del kernel |
| `u-boot/` | Parche del AXP209 (alimentación desde VBUS, sin VHOLD) y scripts para la SD |
| `uvc-bridge/` | Demonio principal: CSI → UVC, MJPEG NEON, servidor HTTP, grabación, logo, QR, calibración de color. Más herramientas de prueba |
| `rootfs/` | initramfs: `/init` (gadget USB por configfs, WiFi, watchdog), panel web (CGI en shell) |
| `tools/` | Utilidades del lado PC: consola por ACM, subir/bajar archivos, FEL, diagnósticos, webcam por WiFi, actualización por red |
| `docs/BITACORA.md` | Bitácora técnica detallada de la ingeniería inversa y decisiones |
| `config-ejemplo/` | `wifi.conf` y `camera.conf` de ejemplo |

## Limitaciones conocidas

- El USB del A10 (musb sin DMA) limita el ancho de banda: los formatos sin comprimir son lentos;
  usa MJPEG.
- Con poca luz el sensor alarga la exposición (hasta 7.5 fps) para ganar brillo.
- El sensor no tiene filtro IR-cut: con focos incandescentes o luz mezclada la imagen tiende a
  rosa. Usa "Calibrar blanco" en el panel con una hoja blanca, o pon un filtro IR-cut de 650 nm.
- El micrófono de la unidad probada no entrega señal; el soporte de audio USB (UAC2) existe pero
  sólo se activa creando `mic-on` en la microSD.

## Licencia

GPL-2.0 (ver `LICENSE`), igual que el kernel. Las tablas de registros del sensor provienen del
driver BSP de Allwinner (GPL). Componentes de terceros que `build.sh` descarga: libjpeg-turbo
(BSD/IJG), quirc (ISC), stb_image (dominio público), BusyBox (GPL-2.0), wpa_supplicant (BSD),
tinyalsa (BSD), firmware rtl8188eufw (redistribuible de Realtek, linux-firmware).

Proyecto sin relación con el fabricante. Úsalo bajo tu propio riesgo.
