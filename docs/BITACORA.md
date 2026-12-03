# Cámara Jesurun (placa HD2, Allwinner A10) → webcam

## Hardware identificado
- SoC Allwinner A10, 1 GB RAM (4× Elpida J2108BBDG), PMIC AXP209, NAND Hynix H27UCG8T2ATR 8 GB (MLC, randomizer).
- Firmware original: Android, compilado en `A10/HD2--V1.8` (placa "HD2", como la Veidoo HD2).
- Sensor: **Samsung S5K4EC** (5 MP, AF, ISP integrado), bus I2C1 (`i2c-1`), dirección **0x3C**, FW 0x4EC0 rev 0x0011.
- Bus paralelo 8 bits CSI0: PE0–PE11 función 3; MCLK 24 MHz por PE1.
- Control: PH16 power_en, PH18 STBYN (activo bajo), PH13 RESETN; alimentación LDO3 del AXP209 a 2.8 V.
- En i2c-2 hay otro dispositivo en 0x60 (no es la cámara).

## Alimentación (importante)
- El conector redondo (ACIN) debe estar conectado; sin él la placa se reinicia al arrancar.
- Desde puertos de laptop: encender LDO3 de golpe apaga la placa (pico de corriente). `sensor_on.sh` hace arranque suave.

## Flujo de arranque
1. microSD con `fel-sdboot.sunxi` en offset 8 KB (fuerza modo FEL) y en la partición FAT: zImage, board.dtb, uInitrd, boot.scr.
2. `tools/camboot.sh` — espera FEL, carga U-Boot (config Mini-X) + script que lee kernel/dtb/initrd de la SD.
3. Aparece `/dev/ttyACM0` (gadget serie). Regla udev: /etc/udev/rules.d/70-jesurun-gadget.rules.
4. `tools/cam.py 'comando'` ejecuta en la cámara; `camput.py` sube archivos; `camget.py` baja salida binaria.
5. En la cámara: SD montada en /mnt; `reboot -f` reinicia (vuelve a FEL).
- `boot/board.dtb` = Jesurun Q5 + OTG periférico + i2c1/i2c2 + NAND (ECC none). `board-ecc.dtb` = NAND con ECC HW (lee datos desaleatorizados).

## Estado (2026-12-02): webcam USB funcionando
Kernel propio 6.12.117-hd2 (`src/linux-6.12.117`, config `.config`), arranca desde la microSD
(`boot.scr` -> `zImage-hd2`, `hd2.dtb`, `uInitrd-hd2`). La SD aún tiene `fel-sdboot.sunxi` en 8 KB,
así que arranca en FEL y `tools/camloop.sh` (en la laptop) carga el sistema por USB.

- Driver propio `drivers/media/i2c/s5k4ec.c` (+ `s5k4ec_regs.h` extraído del BSP con `tools/bsp_regs.py`):
  modos 640x480 y 1280x720 YUYV, controles brillo/contraste/saturación/nitidez, balance auto/manual
  (2800-6500 K), enfoque continuo/manual, antiparpadeo 50/60 Hz.
- `sun4i-csi` parcheado: formatos YUYV (paso directo) y NV12M además de YUV420M.
- DT `sun4i-a10-jesurun-hd2.dts`: CSI0 + sensor; OJO polaridad: hsync/vsync-active = 0 en el CSI.
- USB: musb EP1 TX FIFO 2048 doble (sin EP1/EP5 RX). Isócrono 1024 B/microcuadro (~6 MB/s útiles).
  HB-ISO (2-3 paquetes) NO funciona (PIO sin DMA). Modo bulk implementado en f_uvc
  (`usb_f_uvc.bulk=1`) pero el host se traba al detener: desactivado.
- `uvc-bridge/uvc-bridge.c`: puente CSI -> gadget UVC, formatos/tasas: YUYV 640x480@10, YUYV 720p@4,
  NV12 640x480@12, NV12 720p@5; limita el envío al ritmo negociado; mapea controles UVC -> V4L2.
- Gadget configfs (en /init): UVC + UAC2 (micrófono) + ACM (consola). bmControls: un valor por línea.
- Watchdog HW + ramoops (fallos previos se copian a /mnt/crash-*).

## Actualización (2026-12-02, noche)
- **Arranque autónomo**: la SD tiene U-Boot propio (`src/u-boot-2025.01`, Mini-X + parche en
  `board/sunxi/board.c` que fuerza VBUS->IPSOUT del AXP209, reg 0x30 bit 7). Copias:
  `u-boot/u-boot-hd2-vbus.bin` (actual) y `u-boot/u-boot-minix-original.bin`.
  Se puede regrabar desde la propia cámara: `dd if=uboot.bin of=/dev/mmcblk0 bs=1024 seek=8`.
- **Un solo cable**: funciona sólo con el mini-USB (~390 mA en streaming). /init también fuerza reg 0x30.
- **MJPEG** (libjpeg-turbo NEON, `src/ljt`): formato 1 de la webcam. MJPEG 640x480 ~15 fps con luz,
  720p ~7.5 fps. Copiar desde memoria del CSI en bloque (sin caché) antes de separar U/V.
- **Sensor con fps variables** (7.5-30): más claro con poca luz; baja fps en la oscuridad.
- **mic-bridge desactivado** (consumía 100% CPU); se activa creando /mnt/mic-on.
- WiFi RTL8188EUS ya alimentado (PH12) y visible en USB interno.
- Diagnóstico: `tools/axp.sh` (alimentación), `tools/bench.sh` (fps por modo, con v4l2-ctl).

## WiFi y cámara por red (2026-12-02)
- Módulo RTL8188EUS (USB interno 2, alimentado por PH12) con driver `rtl8xxxu` + firmware
  `rtlwifi/rtl8188eufw.bin` (linux-firmware) dentro del initramfs.
- `wpa_supplicant` 2.11 estático (driver wext, cripto interna): `src/wpa_supplicant-2.11`.
- Configuración: `wifi.conf` en la raíz de la microSD (plantilla en `config-ejemplo/wifi.conf`).
  Si no existe, el WiFi no se activa.
- IP por DHCP (`/bin/udhcpc.script`), hora por `rdate`/cabecera HTTP (`/bin/settime.sh`), TZ=CST6.
- `uvc-bridge` sirve MJPEG por HTTP en el puerto 8080: `/` (página), `/stream`, `/snapshot.jpg`.
  Si la webcam USB no está en uso, arranca la captura (MJPEG 640x480); si está en uso en MJPEG,
  comparte los cuadros; si está en YUYV/NV12, la red responde 503.
- OJO: cerrar el dispositivo UVC en la cámara desconecta/reconecta el gadget USB completo
  (cae la consola ttyACM). Para reemplazar binarios en vivo usar `setsid sh -c '...' &`.
- Sin contraseña en el stream (sólo para red doméstica).

## Panel web, grabación y color (2026-12-02, noche)
- Panel de configuración: `http://<ip>/` (busybox httpd + CGI `/www/cgi-bin/config`): imagen, tinte,
  grabación, WiFi, zona horaria, contraseña opcional (usuario admin; protege panel y stream).
- Todo vive en `/mnt/camera.conf` (CLAVE="valor"); `uvc-bridge` lo relee con SIGHUP y calibra el tinte con SIGUSR1.
- Tinte magenta (probable falta de filtro IR): corrección cuadrática en luma u' = u - TINT_U/10*(Y/255)^2,
  aplicada en MJPEG/YUYV/NV12 (USB, red y grabación). Calibrada: TINT_U=152 TINT_V=240.
- Grabación: clips AVI MJPEG en `/mnt/rec/AAAAMMDD-HHMMSS.avi`, duración/fps configurables,
  detección de movimiento opcional, borra los más viejos al pasar REC_KEEP_GB; el AVI registra la tasa real.
- Webcam virtual por WiFi en la laptop: `tools/webcam-wifi.sh [IP] [contraseña]` (v4l2loopback /dev/video10).
- Micrófono (en curso): cambios en kernel: sun4i-dma con residue granularity DESCRIPTOR (antes el
  puntero de ALSA corría ~100x) y ráfaga de captura 4. hw_ptr ya avanza a tiempo real, pero
  pcm_readi (tinyalsa) devuelve al instante datos viejos -> falta depurar (probar arecord/alsa-lib,
  revisar avail/appl_ptr). mic-bridge sigue desactivado (se activa con /mnt/mic-on).

## Rendimiento MJPEG (optimizado)
- sun4i-csi con `allow_cache_hints`: el puente pide búferes con caché (V4L2_MEMORY_FLAG_NON_COHERENT).
- MJPEG captura YUV420M (3 planos) y comprime directo, sin copias ni separar U/V; tinte con tabla por luma
  (el A8 no tiene división por hardware). Coste: VGA ~21 ms/cuadro (capacidad ~47 fps), 720p ~44 ms (~23 fps).
- MJPEG anunciado: 640x480@30, 1280x720@20. En el log aparece `stats:` cada 10 s.
- Con poca luz el sensor baja a 7.5 fps (exposición larga, preferencia del usuario).
- Tinte: la corrección es global; zonas iluminadas por focos incandescentes/halógenos (mucho IR) quedan más
  rosas. Solución real: filtro IR-cut 650 nm delante de la lente o focos LED.

## Gadget USB final
- Se anuncia sólo como webcam UVC (MJPEG/YUYV/NV12 + controles) y consola serie ACM.
- El micrófono USB (UAC2) y `mic-bridge` sólo se activan si existe `/mnt/mic-on` en la SD
  (el micrófono físico de esta unidad no entrega señal).
- Grabaciones: `http://<ip>/cgi-bin/rec` (línea de tiempo, miniaturas `.jpg` por clip, reproductor JS).

## Logo sobre el video
- `/mnt/logo.png` (PNG con transparencia o JPEG), se sube desde el panel (CGI `/www/cgi-bin/logo`, POST crudo).
- camera.conf: LOGO (0/1), LOGO_POS (tl/tr/bl/br), LOGO_SIZE (% del ancho), LOGO_OPACITY (%).
- `uvc-bridge` lo decodifica con stb_image (`src/stb`), lo escala por promedio de área y lo pasa a YUV una vez
  por resolución; se mezcla en MJPEG (planos), YUYV y NV12: aparece en webcam USB, red y grabaciones.

## Alimentación en puertos débiles, color y QR (2026-12-03)
- Reinicios en puertos USB débiles (minipc): VHOLD del AXP209 desactivado (U-Boot y /init: reg 0x30 bit 6 = 0),
  CPU limitada a 864 MHz (CPU_MAX en camera.conf / panel), WiFi arranca 15 s después.
- Balance de blancos personalizado: controles RED_BALANCE/BLUE_BALANCE en s5k4ec.c; botón "Calibrar blanco"
  (SIGUSR2 a uvc-bridge) itera ganancias hasta neutralizar las zonas claras; guarda AWB=0, WB_R, WB_B.
  Con luz mezclada (ventana + foco) un solo balance no deja neutras todas las zonas: falta filtro IR-cut.
- Tinte automático (TINT_AUTO) disponible pero no recomendado: el problema dominante era el AWB del sensor.
- WiFi por QR: uvc-bridge usa quirc (src/quirc, ISC) para leer el QR "compartir red" (WIFI:T:..;S:..;P:..;;)
  cuando no hay red (primeros 10 min) o al pulsar el botón del panel (/tmp/qrscan, 2 min). Agrega la red a
  /mnt/wifi.conf (SSID en hex, priority=5) y ejecuta /bin/wifi-up.sh.
- Actualizaciones por red: `curl --data-binary @uInitrd-hd2 "http://<ip>/cgi-bin/update?f=uInitrd-hd2"`
  (también zImage-hd2, hd2.dtb, boot.scr; valida formato y reemplaza de forma atómica). Reiniciar desde el panel.

## Respaldo / microSD nueva
- `sudo ./crear-microsd.sh /dev/sdX`: crea una microSD de arranque desde cero (cualquier tarjeta >= 1 GB):
  partición FAT32, U-Boot en 8 KB, kernel/DTB/initramfs/boot.scr y restaura `sd-respaldo/{camera,wifi}.conf`.
- `tools/respaldar-config.sh`: actualiza `sd-respaldo/` con la configuración actual de la cámara.
- No se instala en la NAND interna: está degradada (muchos errores de bit) y la SD es más fiable.

## Pendiente
1. Micrófono: software resuelto (sun4i-dma residue DESCRIPTOR + mic-bridge con ioctl READI/WRITEI
   directos, porque pcm_readi/pcm_writei de tinyalsa 2.0.0 no transfieren tras la 1a llamada; PREPARE
   explícito). Pero NO entra señal acústica por ninguna entrada (ADCIS 0-7 probadas con audio sonando):
   revisar cables del micrófono (puntos MIC1) o alimentación. Ganancia: el driver fuerza PREG1=1 en cada
   captura (FIXME en sun4i_codec_prepare_capture); probar PREG1=3/VADCG=5 vía devmem 0x01C22C28.
2. Más fps: optimizar MJPEG (multihilo no aplica: 1 núcleo) o arreglar bulk.
