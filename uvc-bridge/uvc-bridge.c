// SPDX-License-Identifier: GPL-2.0
/*
 * uvc-bridge: puente entre el capturador CSI (sun4i-csi + S5K4EC) y el gadget UVC.
 *
 * - Atiende probe/commit UVC para varios formatos/tamaños (ver tabla fmts[],
 *   que debe coincidir con la configuración configfs creada en /init).
 * - Al recibir STREAMON ajusta el modo del sensor (subdev), arranca la captura
 *   y copia cada cuadro al gadget.
 * - Traduce los controles UVC (brillo, contraste, balance, enfoque...) a los
 *   controles V4L2 del sensor.
 *
 * uso: uvc-bridge [-m maxpacket | -b payload]
 *   -b: modo bulk; el stream arranca con COMMIT y se detiene si el host deja de leer
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <math.h>
#include <signal.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <sys/stat.h>
#include <dirent.h>

static double now_s(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}
#include <linux/videodev2.h>
#include <linux/v4l2-subdev.h>
#include <linux/media-bus-format.h>
#include <linux/usb/ch9.h>
#include <linux/usb/g_uvc.h>
#include <linux/usb/video.h>
#include <turbojpeg.h>
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO_WRITE
#include "stb_image.h"
#include "quirc.h"

#define NBUF 4
#define MAXPLANES 3

/* ---- formatos anunciados (mismo orden que en configfs) ---- */
struct frame { int w, h; unsigned interval; };	/* interval en 100 ns */
struct format { unsigned fourcc; int bpp; int nframes; struct frame frames[2]; };
static const struct format fmts[] = {
	/* MJPEG: comprimido en la cámara (libjpeg-turbo), casi sin límite de USB */
	{ V4L2_PIX_FMT_MJPEG, 8, 2, { { 640, 480, 333333 }, { 1280, 720, 500000 } } },
	/* tasas acordes a ~8 MB/s (isócrono 1024 B por microcuadro) */
	{ V4L2_PIX_FMT_YUYV, 16, 2, { { 640, 480, 1000000 }, { 1280, 720, 2500000 } } },
	{ V4L2_PIX_FMT_NV12, 12, 2, { { 640, 480, 833333 }, { 1280, 720, 2000000 } } },
};
#define NFMTS (int)(sizeof(fmts) / sizeof(fmts[0]))

/* ---- controles UVC -> V4L2 ---- */
#define CT_ID 1		/* bTerminalID de la cámara (default configfs) */
#define PU_ID 2		/* bUnitID del processing unit (default configfs) */
struct ctrl { int entity, selector, size; unsigned cid; };
static const struct ctrl ctrls[] = {
	{ CT_ID, UVC_CT_FOCUS_ABSOLUTE_CONTROL, 2, V4L2_CID_FOCUS_ABSOLUTE },
	{ CT_ID, UVC_CT_FOCUS_AUTO_CONTROL, 1, V4L2_CID_FOCUS_AUTO },
	{ PU_ID, UVC_PU_BRIGHTNESS_CONTROL, 2, V4L2_CID_BRIGHTNESS },
	{ PU_ID, UVC_PU_CONTRAST_CONTROL, 2, V4L2_CID_CONTRAST },
	{ PU_ID, UVC_PU_POWER_LINE_FREQUENCY_CONTROL, 1, V4L2_CID_POWER_LINE_FREQUENCY },
	{ PU_ID, UVC_PU_SATURATION_CONTROL, 2, V4L2_CID_SATURATION },
	{ PU_ID, UVC_PU_SHARPNESS_CONTROL, 2, V4L2_CID_SHARPNESS },
	{ PU_ID, UVC_PU_WHITE_BALANCE_TEMPERATURE_CONTROL, 2, V4L2_CID_WHITE_BALANCE_TEMPERATURE },
	{ PU_ID, UVC_PU_WHITE_BALANCE_TEMPERATURE_AUTO_CONTROL, 1, V4L2_CID_AUTO_WHITE_BALANCE },
};
#define NCTRLS (int)(sizeof(ctrls) / sizeof(ctrls[0]))

struct buf { void *mem[MAXPLANES]; size_t len[MAXPLANES]; };

static int maxpacket = 3072;
static int bulk;			/* -b: gadget en modo bulk (usb_f_uvc.bulk=1) */
static time_t last_done;
static double next_send;		/* limitador: próximo envío permitido (s) */
static int cap_fd = -1, uvc_fd = -1, sensor_fd = -1, csi_sd_fd = -1;
static struct buf cap_buf[NBUF], uvc_buf[NBUF];
static int cap_planes;
static int uvc_free[NBUF];
static int streaming, uvc_streamon;
static const struct format *cur_fmt;
static const struct frame *cur_frame;
static unsigned frame_size;

static struct uvc_streaming_control probe, commit;
static int pending_cs;			/* VS control pendiente de DATA */
static const struct ctrl *pending_ctrl;	/* control VC pendiente de DATA */
static unsigned long frames_in, frames_out;

/* MJPEG */
static tjhandle tj;
static int jpeg_quality = 80;

static void die(const char *m) { perror(m); exit(1); }

static int open_by_name(const char *prefix, const char *want)
{
	char path[300], name[128];
	struct dirent *d;
	DIR *dir = opendir("/sys/class/video4linux");
	int fd = -1;

	if (!dir)
		return -1;
	while (fd < 0 && (d = readdir(dir))) {
		FILE *f;
		if (strncmp(d->d_name, prefix, strlen(prefix)))
			continue;
		snprintf(path, sizeof(path), "/sys/class/video4linux/%s/name", d->d_name);
		f = fopen(path, "r");
		if (!f)
			continue;
		if (fgets(name, sizeof(name), f) && strstr(name, want)) {
			snprintf(path, sizeof(path), "/dev/%s", d->d_name);
			fd = open(path, O_RDWR | O_NONBLOCK);
		}
		fclose(f);
	}
	closedir(dir);
	return fd;
}

/* Completa un control de streaming válido a partir de índices pedidos */
static void fill_ctrl(struct uvc_streaming_control *c, int fi, int fri)
{
	const struct format *f;
	const struct frame *fr;

	if (fi < 1 || fi > NFMTS)
		fi = 1;
	f = &fmts[fi - 1];
	if (fri < 1 || fri > f->nframes)
		fri = 1;
	fr = &f->frames[fri - 1];
	memset(c, 0, sizeof(*c));
	c->bmHint = 1;
	c->bFormatIndex = fi;
	c->bFrameIndex = fri;
	c->dwFrameInterval = fr->interval;
	c->dwMaxVideoFrameSize = fr->w * fr->h * f->bpp / 8;
	c->dwMaxPayloadTransferSize = maxpacket;
	c->bmFramingInfo = 3;
	c->bPreferedVersion = 1;
	c->bMaxVersion = 1;
}

/* ---------- sensor / CSI ---------- */
static void set_subdev_fmt(int fd, int pad, int w, int h)
{
	struct v4l2_subdev_format sf = { .which = V4L2_SUBDEV_FORMAT_ACTIVE, .pad = pad };

	if (fd < 0)
		return;
	sf.format.width = w;
	sf.format.height = h;
	sf.format.code = MEDIA_BUS_FMT_YUYV8_2X8;
	sf.format.field = V4L2_FIELD_NONE;
	if (ioctl(fd, VIDIOC_SUBDEV_S_FMT, &sf) < 0)
		perror("SUBDEV_S_FMT");
}

static void cap_start(void)
{
	enum v4l2_buf_type t = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
	struct v4l2_format fmt = { .type = t };
	/* búferes con caché: la CPU los lee ~2x más rápido (vb2 invalida la caché en DQBUF) */
	struct v4l2_requestbuffers rb = { .count = NBUF, .type = t, .memory = V4L2_MEMORY_MMAP,
					  .flags = V4L2_MEMORY_FLAG_NON_COHERENT };
	int i, p;

	set_subdev_fmt(sensor_fd, 0, cur_frame->w, cur_frame->h);
	set_subdev_fmt(csi_sd_fd, 0, cur_frame->w, cur_frame->h);

	fmt.fmt.pix_mp.width = cur_frame->w;
	fmt.fmt.pix_mp.height = cur_frame->h;
	/* MJPEG: YUV420 en 3 planos, lo que pide libjpeg-turbo (sin separar U/V) */
	fmt.fmt.pix_mp.pixelformat = cur_fmt->fourcc == V4L2_PIX_FMT_YUYV ? V4L2_PIX_FMT_YUYV :
				     cur_fmt->fourcc == V4L2_PIX_FMT_NV12 ? V4L2_PIX_FMT_NV12M :
				     V4L2_PIX_FMT_YUV420M;
	if (ioctl(cap_fd, VIDIOC_S_FMT, &fmt) < 0)
		die("cap S_FMT");
	cap_planes = fmt.fmt.pix_mp.num_planes;
	if (ioctl(cap_fd, VIDIOC_REQBUFS, &rb) < 0)
		die("cap REQBUFS");
	for (i = 0; i < NBUF; i++) {
		struct v4l2_plane pl[MAXPLANES];
		struct v4l2_buffer b = { .type = t, .memory = V4L2_MEMORY_MMAP,
			.index = i, .m.planes = pl, .length = cap_planes };
		if (ioctl(cap_fd, VIDIOC_QUERYBUF, &b) < 0)
			die("cap QUERYBUF");
		for (p = 0; p < cap_planes; p++) {
			cap_buf[i].len[p] = pl[p].length;
			cap_buf[i].mem[p] = mmap(NULL, pl[p].length, PROT_READ | PROT_WRITE, MAP_SHARED,
						 cap_fd, pl[p].m.mem_offset);
			if (cap_buf[i].mem[p] == MAP_FAILED)
				die("cap mmap");
		}
		if (ioctl(cap_fd, VIDIOC_QBUF, &b) < 0)
			die("cap QBUF");
	}
	if (ioctl(cap_fd, VIDIOC_STREAMON, &t) < 0)
		die("cap STREAMON");
}

static void cap_stop(void)
{
	enum v4l2_buf_type t = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
	struct v4l2_requestbuffers rb = { .count = 0, .type = t, .memory = V4L2_MEMORY_MMAP };
	int i, p;

	ioctl(cap_fd, VIDIOC_STREAMOFF, &t);
	for (i = 0; i < NBUF; i++)
		for (p = 0; p < MAXPLANES; p++)
			if (cap_buf[i].mem[p] && cap_buf[i].mem[p] != MAP_FAILED)
				munmap(cap_buf[i].mem[p], cap_buf[i].len[p]);
	memset(cap_buf, 0, sizeof(cap_buf));
	ioctl(cap_fd, VIDIOC_REQBUFS, &rb);
}

/* ---------- gadget UVC ---------- */
static void uvc_start(void)
{
	struct v4l2_format fmt = { .type = V4L2_BUF_TYPE_VIDEO_OUTPUT };
	struct v4l2_requestbuffers rb = { .count = NBUF,
		.type = V4L2_BUF_TYPE_VIDEO_OUTPUT, .memory = V4L2_MEMORY_MMAP };
	int i;

	fmt.fmt.pix.width = cur_frame->w;
	fmt.fmt.pix.height = cur_frame->h;
	fmt.fmt.pix.pixelformat = cur_fmt->fourcc;
	fmt.fmt.pix.sizeimage = frame_size;
	if (ioctl(uvc_fd, VIDIOC_S_FMT, &fmt) < 0)
		die("uvc S_FMT");
	if (ioctl(uvc_fd, VIDIOC_REQBUFS, &rb) < 0)
		die("uvc REQBUFS");
	for (i = 0; i < (int)rb.count && i < NBUF; i++) {
		struct v4l2_buffer b = { .type = V4L2_BUF_TYPE_VIDEO_OUTPUT,
			.memory = V4L2_MEMORY_MMAP, .index = i };
		if (ioctl(uvc_fd, VIDIOC_QUERYBUF, &b) < 0)
			die("uvc QUERYBUF");
		uvc_buf[i].len[0] = b.length;
		uvc_buf[i].mem[0] = mmap(NULL, b.length, PROT_READ | PROT_WRITE,
					 MAP_SHARED, uvc_fd, b.m.offset);
		if (uvc_buf[i].mem[0] == MAP_FAILED)
			die("uvc mmap");
		uvc_free[i] = 1;
	}
	uvc_streamon = 0;
}

static void uvc_stop(void)
{
	enum v4l2_buf_type t = V4L2_BUF_TYPE_VIDEO_OUTPUT;
	struct v4l2_requestbuffers rb = { .count = 0, .type = t, .memory = V4L2_MEMORY_MMAP };
	int i;

	ioctl(uvc_fd, VIDIOC_STREAMOFF, &t);
	for (i = 0; i < NBUF; i++) {
		if (uvc_buf[i].mem[0] && uvc_buf[i].mem[0] != MAP_FAILED)
			munmap(uvc_buf[i].mem[0], uvc_buf[i].len[0]);
		uvc_free[i] = 0;
	}
	memset(uvc_buf, 0, sizeof(uvc_buf));
	ioctl(uvc_fd, VIDIOC_REQBUFS, &rb);
	uvc_streamon = 0;
}

/* ---------- configuración (/mnt/camera.conf, formato CLAVE=valor) ---------- */
#define CONF_PATH "/mnt/camera.conf"
static volatile sig_atomic_t want_reload = 1, want_calib, want_wbcal;
static int tint_u, tint_v;		/* corrección de tinte a brillo máximo (x10) */
static const unsigned char *cur_y;	/* luma del último cuadro (movimiento) */
static short lut_u[256], lut_v[256];	/* corrección por valor de luma (precalculada) */
static void tint_lut(void)
{
	int l;
	for (l = 0; l < 256; l++) {
		lut_u[l] = lut_u[l];
		lut_v[l] = lut_v[l];
	}
}
static int rec_on, rec_minutes = 5, rec_fps = 5, rec_motion, rec_keep_gb = 2;
static int logo_on, logo_size = 15, logo_opacity = 100;	/* % del ancho, % */
static int tint_auto;			/* ajustar el tinte solo según la luz */
static double tauto_u, tauto_v, tauto_next;
static char logo_pos[4] = "br";				/* tl tr bl br */
static char auth_b64[128];		/* "Basic" esperado; vacío = sin contraseña */
static const struct { const char *key; unsigned cid; } conf_ctrls[] = {
	{ "BRIGHTNESS", V4L2_CID_BRIGHTNESS }, { "CONTRAST", V4L2_CID_CONTRAST },
	{ "SATURATION", V4L2_CID_SATURATION }, { "SHARPNESS", V4L2_CID_SHARPNESS },
	{ "AWB", V4L2_CID_AUTO_WHITE_BALANCE }, { "WB_TEMP", V4L2_CID_WHITE_BALANCE_TEMPERATURE },
	{ "FOCUS_AUTO", V4L2_CID_FOCUS_AUTO }, { "FOCUS", V4L2_CID_FOCUS_ABSOLUTE },
	{ "POWERLINE", V4L2_CID_POWER_LINE_FREQUENCY },
	{ "WB_R", V4L2_CID_RED_BALANCE }, { "WB_B", V4L2_CID_BLUE_BALANCE },
};

static void b64(const unsigned char *in, int n, char *out)
{
	static const char t[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	int i, o = 0;
	for (i = 0; i < n; i += 3) {
		unsigned v = in[i] << 16 | (i + 1 < n ? in[i + 1] << 8 : 0) | (i + 2 < n ? in[i + 2] : 0);
		out[o++] = t[v >> 18 & 63];
		out[o++] = t[v >> 12 & 63];
		out[o++] = i + 1 < n ? t[v >> 6 & 63] : '=';
		out[o++] = i + 2 < n ? t[v & 63] : '=';
	}
	out[o] = 0;
}

static void logo_load(void);

static void conf_load(void)
{
	char line[256], up[200];
	FILE *f = fopen(CONF_PATH, "r");
	int i;

	auth_b64[0] = 0;
	if (!f)
		return;
	while (fgets(line, sizeof(line), f)) {
		char *k = line, *v = strchr(line, '='), *e;
		if (*k == '#' || !v)
			continue;
		*v++ = 0;
		e = v + strcspn(v, "\r\n");
		*e = 0;
		if (*v == '"' && e > v + 1 && e[-1] == '"') {
			v++;
			e[-1] = 0;
		}
		if (!strcmp(k, "TINT_U")) tint_u = atoi(v);
		else if (!strcmp(k, "TINT_V")) tint_v = atoi(v);
		else if (!strcmp(k, "JPEG_Q")) jpeg_quality = atoi(v);
		else if (!strcmp(k, "RECORD")) rec_on = atoi(v);
		else if (!strcmp(k, "REC_MINUTES")) rec_minutes = atoi(v) > 0 ? atoi(v) : 5;
		else if (!strcmp(k, "REC_FPS")) rec_fps = atoi(v) > 0 && atoi(v) <= 30 ? atoi(v) : 5;
		else if (!strcmp(k, "REC_MOTION")) rec_motion = atoi(v);
		else if (!strcmp(k, "REC_KEEP_GB")) rec_keep_gb = atoi(v) > 0 ? atoi(v) : 2;
		else if (!strcmp(k, "LOGO")) logo_on = atoi(v);
		else if (!strcmp(k, "TINT_AUTO")) tint_auto = atoi(v);
		else if (!strcmp(k, "LOGO_SIZE")) logo_size = atoi(v) >= 3 && atoi(v) <= 60 ? atoi(v) : 15;
		else if (!strcmp(k, "LOGO_OPACITY")) logo_opacity = atoi(v) >= 0 && atoi(v) <= 100 ? atoi(v) : 100;
		else if (!strcmp(k, "LOGO_POS") && strlen(v) == 2) strcpy(logo_pos, v);
		else if (!strcmp(k, "PASSWORD") && *v && strlen(v) < 64) {
			snprintf(up, sizeof(up), "admin:%s", v);
			b64((unsigned char *)up, strlen(up), auth_b64);
		}
		for (i = 0; i < (int)(sizeof(conf_ctrls) / sizeof(conf_ctrls[0])); i++)
			if (!strcmp(k, conf_ctrls[i].key) && *v && sensor_fd >= 0) {
				struct v4l2_control c = { .id = conf_ctrls[i].cid, .value = atoi(v) };
				ioctl(sensor_fd, VIDIOC_S_CTRL, &c);
			}
	}
	fclose(f);
	if (tj)
		tj3Set(tj, TJPARAM_QUALITY, jpeg_quality);
	tauto_u = tint_u;	/* el automático parte del último valor guardado */
	tauto_v = tint_v;
	tint_lut();
	logo_load();
	fprintf(stderr, "configuración: tinte U%+d V%+d, calidad %d, contraseña %s, grabación %s\n",
		tint_u, tint_v, jpeg_quality, auth_b64[0] ? "sí" : "no",
		rec_on ? (rec_motion ? "por movimiento" : "continua") : "no");
}

/* Reescribe (o agrega) una clave en camera.conf */
static void conf_set(const char *key, int val)
{
	char line[256], tmp[] = CONF_PATH ".tmp";
	FILE *in = fopen(CONF_PATH, "r"), *out = fopen(tmp, "w");
	int done = 0, kl = strlen(key);

	if (!out) {
		if (in) fclose(in);
		return;
	}
	while (in && fgets(line, sizeof(line), in)) {
		if (!strncmp(line, key, kl) && line[kl] == '=') {
			fprintf(out, "%s=%d\n", key, val);
			done = 1;
		} else
			fputs(line, out);
	}
	if (!done)
		fprintf(out, "%s=%d\n", key, val);
	if (in) fclose(in);
	fclose(out);
	rename(tmp, CONF_PATH);
	sync();
}

/*
 * Corrección del tinte (magenta por infrarrojo): proporcional al brillo,
 * u' = u - tint_u/10 * (Y/255)^2: fuerte en blancos, suave en tonos medios (piel).
 */
static inline unsigned char clip8(int x) { return x < 0 ? 0 : x > 255 ? 255 : x; }

/*
 * Tinte automático: cada ~1 s estima el tinte de las zonas claras (antes de corregir)
 * y acerca la corrección poco a poco (10 % por paso).
 * fmt 0: planos Y,U(C),V(V2); 1: NV12 Y + UV(C); 2: YUYV empaquetado en Y.
 */
static void tint_auto_step(const unsigned char *Y, const unsigned char *C, const unsigned char *V2,
			   int w, int h, int fmt)
{
	double su = 0, sv = 0, sy = 0, t = now_s();
	long n = 0;
	int x, y;

	if (!tint_auto || t < tauto_next)
		return;
	tauto_next = t + 1.0;
	for (y = 0; y < h; y += 8)
		for (x = 0; x < w; x += 8) {
			int l, u, v;
			if (fmt == 2) {
				const unsigned char *p = Y + y * w * 2 + (x & ~1) * 2;
				l = p[0]; u = p[1]; v = p[3];
			} else if (fmt == 1) {
				l = Y[y * w + x];
				u = C[(y / 2) * w + (x & ~1)]; v = C[(y / 2) * w + (x & ~1) + 1];
			} else {
				l = Y[y * w + x];
				u = C[(y / 2) * (w / 2) + x / 2];
				v = V2[(y / 2) * (w / 2) + x / 2];
			}
			if (l > 140 && l < 250) {
				su += u - 128; sv += v - 128; sy += (double)l * l; n++;
			}
		}
	if (n < (w / 8) * (h / 8) / 20)		/* < 5 % de zonas claras: no ajustar */
		return;
	/* corrección que neutralizaría esas zonas (modelo cuadrático), suavizada */
	tauto_u += (su / n * 650250 / (sy / n) - tauto_u) * 0.1;
	tauto_v += (sv / n * 650250 / (sy / n) - tauto_v) * 0.1;
	tint_u = tauto_u < 0 ? 0 : tauto_u > 400 ? 400 : (int)tauto_u;
	tint_v = tauto_v < 0 ? 0 : tauto_v > 400 ? 400 : (int)tauto_v;
	tint_lut();
}

/*
 * Balance de blancos personalizado: con algo blanco a la vista, ajusta las
 * ganancias R/B del sensor (AWB apagado) hasta que las zonas claras queden neutras.
 */
static int wbcal_iter, wbcal_wait, wbcal_r, wbcal_b;	/* wbcal_iter > 0: calibrando */

/* ---------- configurar el WiFi con un código QR ("compartir red" del teléfono) ---------- */
static struct quirc *qr;
static int qr_scan, qr_w, qr_h;
static double qr_next, qr_force_until;

static double uptime_s(void)
{
	double u = 0;
	FILE *f = fopen("/proc/uptime", "r");
	if (f) {
		if (fscanf(f, "%lf", &u) != 1)
			u = 0;
		fclose(f);
	}
	return u;
}

static int wifi_connected(void)
{
	char l[256];
	int c = 0;
	FILE *f = fopen("/proc/net/route", "r");
	while (f && fgets(l, sizeof(l), f))
		if (!strncmp(l, "wlan0\t00000000", 14))
			c = 1;
	if (f)
		fclose(f);
	return c;
}

/* Escanea si no hay red (primeros 10 min) o si se pidió desde el panel (/tmp/qrscan) */
static void qr_update_state(void)
{
	if (!access("/tmp/qrscan", F_OK)) {
		unlink("/tmp/qrscan");
		qr_force_until = now_s() + 120;
		fprintf(stderr, "wifi-qr: escaneo pedido desde el panel (2 min)\n");
	}
	qr_scan = now_s() < qr_force_until || (!wifi_connected() && uptime_s() < 600);
}

/* Campo de "WIFI:T:WPA;S:red;P:clave;;" con escapes \; \, \: \\ */
static int qr_field(const char *p, char key, char *out, int max)
{
	const char *q = p + 5;		/* tras "WIFI:" */
	while (*q) {
		int match = q[0] == key && q[1] == ':';
		int n = 0;
		q += 2;
		while (*q && *q != ';') {
			if (*q == '\\' && q[1])
				q++;
			if (match && n < max - 1)
				out[n++] = *q;
			q++;
		}
		if (match) {
			out[n] = 0;
			return 1;
		}
		if (*q == ';')
			q++;
	}
	return 0;
}

static void qr_wifi(const char *payload)
{
	char ssid[64] = "", pass[80] = "", type[16] = "WPA", hex[130], line[256];
	FILE *f;
	int i;

	if (strncmp(payload, "WIFI:", 5) || !qr_field(payload, 'S', ssid, sizeof(ssid)) || !ssid[0])
		return;
	qr_field(payload, 'P', pass, sizeof(pass));
	qr_field(payload, 'T', type, sizeof(type));
	if (strchr(pass, '"')) {
		fprintf(stderr, "wifi-qr: contraseña con comillas no soportada\n");
		return;
	}
	for (i = 0; ssid[i]; i++)
		sprintf(hex + 2 * i, "%02x", (unsigned char)ssid[i]);
	/* ¿ya la conocemos? */
	f = fopen("/mnt/wifi.conf", "r");
	while (f && fgets(line, sizeof(line), f))
		if (strstr(line, hex)) {
			fclose(f);
			fprintf(stderr, "wifi-qr: la red «%s» ya estaba guardada\n", ssid);
			qr_force_until = 0;
			return;
		}
	if (f)
		fclose(f);
	f = fopen("/mnt/wifi.conf", access("/mnt/wifi.conf", F_OK) ? "w" : "a");
	if (!f)
		return;
	if (ftell(f) == 0)
		fprintf(f, "ctrl_interface=/var/run/wpa_supplicant\ncountry=MX\n");
	fprintf(f, "\n# agregada con código QR\nnetwork={\n\tssid=%s\n", hex);
	if (!strcmp(type, "nopass") || !pass[0])
		fprintf(f, "\tkey_mgmt=NONE\n");
	else
		fprintf(f, "\tpsk=\"%s\"\n\tkey_mgmt=WPA-PSK\n", pass);
	fprintf(f, "\tpriority=5\n}\n");
	fclose(f);
	chmod("/mnt/wifi.conf", 0600);
	sync();
	fprintf(stderr, "wifi-qr: red «%s» guardada, conectando...\n", ssid);
	qr_force_until = 0;
	if (system("sh /bin/wifi-up.sh >/dev/null 2>&1 &") < 0)
		perror("wifi-up");
}

/* Busca un QR en la luma; yuyv: Y intercalado cada 2 bytes */
static void qr_try(const unsigned char *Y, int w, int h, int yuyv)
{
	unsigned char *buf;
	int i, n;
	double t = now_s();

	if (!qr_scan || t < qr_next)
		return;
	qr_next = t + 0.7;
	if (!qr) {
		qr = quirc_new();
		if (!qr)
			return;
	}
	if (w != qr_w || h != qr_h) {
		if (quirc_resize(qr, w, h) < 0)
			return;
		qr_w = w; qr_h = h;
	}
	buf = quirc_begin(qr, NULL, NULL);
	if (yuyv)
		for (i = 0; i < w * h; i++)
			buf[i] = Y[2 * i];
	else
		memcpy(buf, Y, w * h);
	quirc_end(qr);
	n = quirc_count(qr);
	for (i = 0; i < n; i++) {
		struct quirc_code code;
		struct quirc_data data;
		quirc_extract(qr, i, &code);
		if (quirc_decode(&code, &data) == QUIRC_SUCCESS) {
			fprintf(stderr, "wifi-qr: código leído (%d bytes)\n", data.payload_len);
			qr_wifi((const char *)data.payload);
		}
	}
}

static void sensor_set(unsigned cid, int val)
{
	struct v4l2_control c = { .id = cid, .value = val };
	if (sensor_fd >= 0)
		ioctl(sensor_fd, VIDIOC_S_CTRL, &c);
}

static void wbcal_start(void)
{
	wbcal_r = 0x5c0;	/* punto de partida ~4500 K */
	wbcal_b = 0x6a0;
	tint_u = tint_v = 0;
	tint_auto = 0;
	tint_lut();
	sensor_set(V4L2_CID_AUTO_WHITE_BALANCE, 0);
	sensor_set(V4L2_CID_RED_BALANCE, wbcal_r);
	sensor_set(V4L2_CID_BLUE_BALANCE, wbcal_b);
	wbcal_iter = 1;
	wbcal_wait = 6;
	fprintf(stderr, "balance: calibrando...\n");
}

/* Promedio de croma en zonas claras; fmt como en tint_auto_step */
static int bright_stats(const unsigned char *Y, const unsigned char *C, const unsigned char *V2,
			int w, int h, int fmt, double *cb, double *cr, double *yl)
{
	double su = 0, sv = 0, sy = 0;
	long n = 0;
	int x, y;

	for (y = 0; y < h; y += 4)
		for (x = 0; x < w; x += 4) {
			int l, u, v;
			if (fmt == 2) {
				const unsigned char *p = Y + y * w * 2 + (x & ~1) * 2;
				l = p[0]; u = p[1]; v = p[3];
			} else if (fmt == 1) {
				l = Y[y * w + x];
				u = C[(y / 2) * w + (x & ~1)]; v = C[(y / 2) * w + (x & ~1) + 1];
			} else {
				l = Y[y * w + x];
				u = C[(y / 2) * (w / 2) + x / 2]; v = V2[(y / 2) * (w / 2) + x / 2];
			}
			if (l > 110 && l < 245) {
				su += u - 128; sv += v - 128; sy += l; n++;
			}
		}
	if (n < (w / 4) * (h / 4) / 20)
		return -1;
	*cb = su / n; *cr = sv / n; *yl = sy / n;
	return 0;
}

static void wbcal_frame(const unsigned char *Y, const unsigned char *C, const unsigned char *V2,
			int w, int h, int fmt)
{
	double cb, cr, yl;

	if (!wbcal_iter || --wbcal_wait > 0)
		return;
	if (bright_stats(Y, C, V2, w, h, fmt, &cb, &cr, &yl) < 0) {
		fprintf(stderr, "balance: no hay zonas claras; apunta a algo blanco\n");
		wbcal_iter = 0;
		return;
	}
	fprintf(stderr, "balance: paso %d R=%d B=%d -> Cb %+.1f Cr %+.1f\n", wbcal_iter, wbcal_r, wbcal_b, cb, cr);
	if ((fabs(cb) < 1.5 && fabs(cr) < 1.5) || wbcal_iter >= 12) {
		conf_set("AWB", 0);
		conf_set("WB_R", wbcal_r);
		conf_set("WB_B", wbcal_b);
		conf_set("TINT_U", 0);
		conf_set("TINT_V", 0);
		conf_set("TINT_AUTO", 0);
		fprintf(stderr, "balance: listo R=%d B=%d (Cb %+.1f Cr %+.1f)\n", wbcal_r, wbcal_b, cb, cr);
		wbcal_iter = 0;
		return;
	}
	/* Cr ~ (R - Y), Cb ~ (B - Y): escalar ganancias, amortiguado */
	wbcal_r = wbcal_r / (1 + 0.8 * 1.402 * cr / yl);
	wbcal_b = wbcal_b / (1 + 0.8 * 1.772 * cb / yl);
	if (wbcal_r < 0x100) wbcal_r = 0x100; if (wbcal_r > 0x1000) wbcal_r = 0x1000;
	if (wbcal_b < 0x100) wbcal_b = 0x100; if (wbcal_b > 0x1000) wbcal_b = 0x1000;
	sensor_set(V4L2_CID_RED_BALANCE, wbcal_r);
	sensor_set(V4L2_CID_BLUE_BALANCE, wbcal_b);
	wbcal_iter++;
	wbcal_wait = 5;		/* dejar que el sensor aplique las ganancias */
}

/* Calibración automática: llevar a neutro las zonas claras (Y > 170) */
static void calib_planes(const unsigned char *y, const unsigned char *u, const unsigned char *v,
			 int w, int h)
{
	long su = 0, sv = 0, n = 0;
	double sy = 0;
	int x, yy;

	for (yy = 0; yy < h / 2; yy++)
		for (x = 0; x < w / 2; x++) {
			int l = y[(2 * yy) * w + 2 * x];
			if (l > 170) {
				su += u[yy * (w / 2) + x];
				sv += v[yy * (w / 2) + x];
				sy += (double)l * l;
				n++;
			}
		}
	if (n < w * h / 200) {
		fprintf(stderr, "calibración: muy pocas zonas claras\n");
		return;
	}
	tint_u = (int)((su / (double)n - 128) * 650250 / (sy / n));
	tint_v = (int)((sv / (double)n - 128) * 650250 / (sy / n));
	conf_set("TINT_U", tint_u);
	conf_set("TINT_V", tint_v);
	fprintf(stderr, "calibración: tinte U%+d V%+d\n", tint_u, tint_v);
}

/* ---------- logo con transparencia (PNG) sobre el video ---------- */
#define LOGO_PATH "/mnt/logo.png"
static unsigned char *logo_rgba;		/* imagen original */
static int logo_iw, logo_ih;
static unsigned char *lg_y, *lg_u, *lg_v, *lg_a;	/* versión escalada en YUV + alfa */
static int lg_w, lg_h, lg_x, lg_y0, lg_fw, lg_fh;	/* tamaño/posición para el cuadro lg_fw x lg_fh */

static void logo_load(void)
{
	int n;
	free(logo_rgba);
	logo_rgba = NULL;
	lg_fw = 0;			/* forzar re-escalado */
	if (!logo_on)
		return;
	logo_rgba = stbi_load(LOGO_PATH, &logo_iw, &logo_ih, &n, 4);
	fprintf(stderr, "logo: %s\n", logo_rgba ? "cargado" : "no se pudo leer " LOGO_PATH);
}

/* Escala el logo (promedio de área) y lo pasa a YUV para un cuadro de fw x fh */
static void logo_prepare(int fw, int fh)
{
	int x, y, w, h, margin;

	if (!logo_rgba || (fw == lg_fw && fh == lg_fh))
		return;
	w = fw * logo_size / 100 & ~1;
	h = (int)((long)w * logo_ih / logo_iw) & ~1;
	if (w < 2 || h < 2 || h > fh)
		return;
	free(lg_y); free(lg_u); free(lg_v); free(lg_a);
	lg_y = malloc(w * h); lg_u = malloc(w * h); lg_v = malloc(w * h); lg_a = malloc(w * h);
	for (y = 0; y < h; y++)
		for (x = 0; x < w; x++) {
			int sx0 = x * logo_iw / w, sx1 = (x + 1) * logo_iw / w, sy0 = y * logo_ih / h, sy1 = (y + 1) * logo_ih / h;
			long r = 0, g = 0, b = 0, a = 0, cnt = 0, sx, sy;
			if (sx1 <= sx0) sx1 = sx0 + 1;
			if (sy1 <= sy0) sy1 = sy0 + 1;
			for (sy = sy0; sy < sy1; sy++)
				for (sx = sx0; sx < sx1; sx++) {
					const unsigned char *px = logo_rgba + 4 * (sy * logo_iw + sx);
					r += px[0] * px[3]; g += px[1] * px[3]; b += px[2] * px[3];
					a += px[3]; cnt++;
				}
			if (a) { r /= a; g /= a; b /= a; }	/* color promedio ponderado por alfa */
			lg_y[y * w + x] = clip8((299 * r + 587 * g + 114 * b) / 1000);
			lg_u[y * w + x] = clip8(128 + (-169 * r - 331 * g + 500 * b) / 1000);
			lg_v[y * w + x] = clip8(128 + (500 * r - 419 * g - 81 * b) / 1000);
			lg_a[y * w + x] = a / cnt * logo_opacity / 100;
		}
	margin = fw / 40 & ~1;
	lg_w = w; lg_h = h; lg_fw = fw; lg_fh = fh;
	lg_x = logo_pos[1] == 'l' ? margin : (fw - w - margin) & ~1;
	lg_y0 = logo_pos[0] == 't' ? margin : (fh - h - margin) & ~1;
	fprintf(stderr, "logo: %dx%d en (%d,%d) para %dx%d\n", w, h, lg_x, lg_y0, fw, fh);
}

#define BLEND(dst, src, a) ((dst) = (dst) + (((src) - (dst)) * (a) + 127) / 255)

/* Planos separados Y, U, V (YUV420; cstride = ancho de croma) */
static void logo_planar(unsigned char *Y, unsigned char *U, unsigned char *V, int fw, int fh, int cstride)
{
	int x, y;
	if (!logo_on || !logo_rgba)
		return;
	logo_prepare(fw, fh);
	if (lg_fw != fw)
		return;
	for (y = 0; y < lg_h; y++)
		for (x = 0; x < lg_w; x++) {
			int a = lg_a[y * lg_w + x];
			if (a)
				BLEND(Y[(lg_y0 + y) * fw + lg_x + x], lg_y[y * lg_w + x], a);
		}
	for (y = 0; y < lg_h; y += 2)
		for (x = 0; x < lg_w; x += 2) {
			int i = y * lg_w + x, a = lg_a[i];
			int c = (lg_y0 + y) / 2 * cstride + (lg_x + x) / 2;
			if (a) {
				BLEND(U[c], lg_u[i], a);
				BLEND(V[c], lg_v[i], a);
			}
		}
}

/* NV12: Y + UV intercalado */
static void logo_nv12(unsigned char *Y, unsigned char *UV, int fw, int fh)
{
	int x, y;
	if (!logo_on || !logo_rgba)
		return;
	logo_prepare(fw, fh);
	if (lg_fw != fw)
		return;
	for (y = 0; y < lg_h; y++)
		for (x = 0; x < lg_w; x++) {
			int a = lg_a[y * lg_w + x];
			if (a)
				BLEND(Y[(lg_y0 + y) * fw + lg_x + x], lg_y[y * lg_w + x], a);
		}
	for (y = 0; y < lg_h; y += 2)
		for (x = 0; x < lg_w; x += 2) {
			int i = y * lg_w + x, a = lg_a[i];
			unsigned char *c = UV + (lg_y0 + y) / 2 * fw + (lg_x + x);
			if (a) {
				BLEND(c[0], lg_u[i], a);
				BLEND(c[1], lg_v[i], a);
			}
		}
}

/* YUYV empaquetado: Y0 U Y1 V */
static void logo_yuyv(unsigned char *p, int fw, int fh)
{
	int x, y;
	if (!logo_on || !logo_rgba)
		return;
	logo_prepare(fw, fh);
	if (lg_fw != fw)
		return;
	for (y = 0; y < lg_h; y++) {
		unsigned char *row = p + (lg_y0 + y) * fw * 2 + lg_x * 2;
		for (x = 0; x < lg_w; x += 2) {
			int i = y * lg_w + x, a0 = lg_a[i], a1 = lg_a[i + 1];
			if (a0) BLEND(row[2 * x], lg_y[i], a0);
			if (a1) BLEND(row[2 * x + 2], lg_y[i + 1], a1);
			if (a0) {
				BLEND(row[2 * x + 1], lg_u[i], a0);
				BLEND(row[2 * x + 3], lg_v[i], a0);
			}
		}
	}
}

/* ---------- grabación AVI (MJPEG) en la microSD ---------- */
#define REC_DIR "/mnt/rec"
static FILE *avi;
static char avi_path[64];		/* ruta del clip abierto */
static long avi_movi, avi_frames_pos, avi_len_pos, avi_nframes, avi_usec_pos, avi_scale_pos;
static double avi_t0f;
static int avi_w, avi_h;
static unsigned *avi_idx;		/* pares offset,tamaño */
static long avi_idx_n, avi_idx_cap;
static time_t avi_t0, last_motion;
static double next_rec;
static unsigned char *motion_prev;	/* luma reducida del cuadro anterior */

static void w32(FILE *f, unsigned v) { fwrite(&v, 4, 1, f); }	/* ARM es little-endian */
static void w16(FILE *f, unsigned v) { unsigned short x = v; fwrite(&x, 2, 1, f); }
static void wcc(FILE *f, const char *c) { fwrite(c, 4, 1, f); }

/* Borra los clips más viejos hasta quedar bajo el límite de espacio */
static void rec_trim(void)
{
	struct dirent **l;
	unsigned long long total = 0, lim = (unsigned long long)rec_keep_gb << 30;
	int n = scandir(REC_DIR, &l, NULL, alphasort), i;
	char path[300];
	struct stat st;

	if (n < 0)
		return;
	for (i = 0; i < n; i++) {
		snprintf(path, sizeof(path), REC_DIR "/%s", l[i]->d_name);
		if (l[i]->d_name[0] != '.' && !stat(path, &st))
			total += st.st_size;
	}
	for (i = 0; i < n && total > lim; i++) {	/* orden alfabético = cronológico */
		if (l[i]->d_name[0] == '.')
			continue;
		snprintf(path, sizeof(path), REC_DIR "/%s", l[i]->d_name);
		if (!stat(path, &st) && !unlink(path)) {
			total -= st.st_size;
			fprintf(stderr, "grabación: borrado %s\n", l[i]->d_name);
		}
	}
	for (i = 0; i < n; i++)
		free(l[i]);
	free(l);
}

static void avi_close(void)
{
	long end, i;

	if (!avi)
		return;
	end = ftell(avi);
	wcc(avi, "idx1");
	w32(avi, avi_idx_n * 16);
	for (i = 0; i < avi_idx_n; i++) {
		wcc(avi, "00dc");
		w32(avi, 0x10);			/* AVIIF_KEYFRAME */
		w32(avi, avi_idx[2 * i]);
		w32(avi, avi_idx[2 * i + 1]);
	}
	end = ftell(avi);
	fseek(avi, 4, SEEK_SET);	w32(avi, end - 8);		/* RIFF */
	fseek(avi, avi_frames_pos, SEEK_SET); w32(avi, avi_nframes);	/* avih.dwTotalFrames */
	fseek(avi, avi_len_pos, SEEK_SET); w32(avi, avi_nframes);	/* strh.dwLength */
	{	/* tasa real (con poca luz el sensor da menos fps de los pedidos) */
		unsigned ms = (unsigned)((now_s() - avi_t0f) * 1000);
		if (avi_nframes > 1 && ms > 0) {
			fseek(avi, avi_usec_pos, SEEK_SET); w32(avi, (unsigned)(ms * 1000ULL / avi_nframes));
			fseek(avi, avi_scale_pos, SEEK_SET); w32(avi, ms); w32(avi, avi_nframes * 1000);
		}
	}
	fseek(avi, avi_movi - 8, SEEK_SET);	/* tamaño de LIST movi (antes de "movi") */
	w32(avi, (end - avi_idx_n * 16 - 8) - (avi_movi - 4));
	fclose(avi);
	sync();
	avi = NULL;
	fprintf(stderr, "grabación: clip cerrado (%ld cuadros)\n", avi_nframes);
}

static int avi_open(int w, int h)
{
	char path[64];
	time_t t = time(NULL);
	struct tm tm;
	long p;

	mkdir(REC_DIR, 0755);
	rec_trim();
	localtime_r(&t, &tm);
	strftime(path, sizeof(path), REC_DIR "/%Y%m%d-%H%M%S.avi", &tm);
	strcpy(avi_path, path);
	avi = fopen(path, "wb");
	if (!avi) {
		perror(path);
		return -1;
	}
	setvbuf(avi, NULL, _IOFBF, 65536);
	avi_w = w; avi_h = h; avi_nframes = 0; avi_idx_n = 0; avi_t0 = t; avi_t0f = now_s();
	wcc(avi, "RIFF"); w32(avi, 0); wcc(avi, "AVI ");
	wcc(avi, "LIST"); w32(avi, 4 + 8 + 56 + 8 + 4 + 8 + 56 + 8 + 40); wcc(avi, "hdrl");
	wcc(avi, "avih"); w32(avi, 56);
	avi_usec_pos = ftell(avi);
	w32(avi, 1000000 / rec_fps); w32(avi, 0); w32(avi, 0); w32(avi, 0x10);
	avi_frames_pos = ftell(avi); w32(avi, 0);
	w32(avi, 0); w32(avi, 1); w32(avi, w * h); w32(avi, w); w32(avi, h);
	w32(avi, 0); w32(avi, 0); w32(avi, 0); w32(avi, 0);
	wcc(avi, "LIST"); w32(avi, 4 + 8 + 56 + 8 + 40); wcc(avi, "strl");
	wcc(avi, "strh"); w32(avi, 56);
	wcc(avi, "vids"); wcc(avi, "MJPG"); w32(avi, 0); w32(avi, 0); w32(avi, 0);
	avi_scale_pos = ftell(avi);
	w32(avi, 1); w32(avi, rec_fps); w32(avi, 0);
	avi_len_pos = ftell(avi); w32(avi, 0);
	w32(avi, w * h); w32(avi, (unsigned)-1); w32(avi, 0);
	w16(avi, 0); w16(avi, 0); w16(avi, w); w16(avi, h);
	wcc(avi, "strf"); w32(avi, 40);
	w32(avi, 40); w32(avi, w); w32(avi, h); w16(avi, 1); w16(avi, 24);
	wcc(avi, "MJPG"); w32(avi, w * h * 3); w32(avi, 0); w32(avi, 0); w32(avi, 0); w32(avi, 0);
	wcc(avi, "LIST"); w32(avi, 0); wcc(avi, "movi");
	avi_movi = ftell(avi);		/* datos después de "movi" */
	p = avi_movi;
	(void)p;
	fprintf(stderr, "grabación: nuevo clip %s (%dx%d @ %d fps)\n", path, w, h, rec_fps);
	return 0;
}

static void avi_write(const unsigned char *j, size_t n)
{
	long off = ftell(avi) - (avi_movi - 4);		/* relativo a "movi" */

	wcc(avi, "00dc");
	w32(avi, n);
	fwrite(j, 1, n, avi);
	if (n & 1)
		fputc(0, avi);
	if (avi_idx_n + 1 > avi_idx_cap) {
		avi_idx_cap = avi_idx_cap ? avi_idx_cap * 2 : 1024;
		avi_idx = realloc(avi_idx, avi_idx_cap * 2 * sizeof(unsigned));
	}
	avi_idx[2 * avi_idx_n] = off;
	avi_idx[2 * avi_idx_n + 1] = n;
	avi_idx_n++;
	avi_nframes++;
	if (avi_nframes % (rec_fps * 10) == 0)
		fflush(avi);
}

/* Movimiento: diferencia media de la luma reducida (1/8) contra el cuadro anterior */
static int motion_detect(const unsigned char *y, int w, int h)
{
	int sw = w / 8, sh = h / 8, x, yy;
	long diff = 0;

	if (!motion_prev) {
		motion_prev = calloc(1, 160 * 90 * 4);
		return 0;
	}
	for (yy = 0; yy < sh; yy++)
		for (x = 0; x < sw; x++) {
			int v = y[(yy * 8) * w + x * 8], d = v - motion_prev[yy * sw + x];
			diff += d < 0 ? -d : d;
			motion_prev[yy * sw + x] = v;
		}
	return diff / (sw * sh) > 6;	/* umbral empírico */
}

/* Llamada con cada JPEG nuevo (de USB o red) cuando la grabación está activa */
static void rec_frame(const unsigned char *j, size_t n)
{
	time_t t = time(NULL);

	if (rec_motion) {
		if (cur_y && motion_detect(cur_y, cur_frame->w, cur_frame->h))
			last_motion = t;
		if (t - last_motion > 10) {	/* 10 s sin movimiento: cerrar */
			avi_close();
			return;
		}
	}
	if (avi && (avi_w != cur_frame->w || avi_h != cur_frame->h ||
		    t - avi_t0 >= rec_minutes * 60))
		avi_close();
	if (!avi) {
		char thumb[64];
		FILE *f;

		if (avi_open(cur_frame->w, cur_frame->h) < 0)
			return;
		/* miniatura: el primer cuadro del clip, junto al .avi */
		strcpy(thumb, avi_path);
		strcpy(strrchr(thumb, '.'), ".jpg");
		f = fopen(thumb, "wb");
		if (f) {
			fwrite(j, 1, n, f);
			fclose(f);
		}
	}
	avi_write(j, n);
}

/* ---------- servidor HTTP MJPEG ---------- */
#define MAXCLI 8
#define CLI_REQ 0		/* leyendo la petición */
#define CLI_STREAM 1		/* multipart/x-mixed-replace */
#define CLI_SNAP 2		/* una sola foto */
struct client { int fd; int mode; int rlen; char req[512]; };
static struct client cli[MAXCLI];
static int http_fd = -1, http_port = 8080;
static int cap_active;			/* captura CSI en marcha (USB o red) */
static unsigned char *jbuf;		/* último JPEG comprimido */
static size_t jbuf_cap;
static double next_net;
static double cap_t0;			/* inicio de la captura (para esperar a la exposición) */

static int clients_wanted(void)
{
	int i;
	for (i = 0; i < MAXCLI; i++)
		if (cli[i].fd > 0 && cli[i].mode != CLI_REQ)
			return 1;
	return 0;
}

/* ¿Hace falta la captura aunque no haya webcam USB? (clientes de red o grabación) */
static int net_wanted(void)
{
	return rec_on || wbcal_iter || qr_scan || clients_wanted();
}

static void mjpeg_alloc(int w, int h)
{
	free(jbuf);
	jbuf_cap = w * h;
	jbuf = malloc(jbuf_cap);
}

/* Comprime el cuadro NV12M del búfer de captura idx en jbuf; devuelve tamaño o 0 */
static double stat_ms, stat_t0;
static unsigned long stat_n, stat_in;

/* Comprime el cuadro YUV420M del búfer de captura idx en jbuf; devuelve tamaño o 0 */
static size_t encode_jpeg(int idx)
{
	int w = cur_frame->w, h = cur_frame->h, x, yy;
	unsigned char *y = cap_buf[idx].mem[0], *u = cap_buf[idx].mem[1], *v = cap_buf[idx].mem[2];
	const unsigned char *planes[3] = { y, u, v };
	size_t jsz = jbuf_cap;
	double t0 = now_s();

	cur_y = y;
	qr_try(y, w, h, 0);
	wbcal_frame(y, u, v, w, h, 0);
	tint_auto_step(y, u, v, w, h, 0);
	if (want_calib) {
		calib_planes(y, u, v, w, h);
		want_calib = 0;
		tint_lut();
	}
	if (tint_u || tint_v)
		for (yy = 0; yy < h / 2; yy++) {
			const unsigned char *yr = y + 2 * yy * w;
			unsigned char *ur = u + yy * (w / 2), *vr = v + yy * (w / 2);
			for (x = 0; x < w / 2; x++) {
				int l = yr[2 * x];
				ur[x] = clip8(ur[x] - lut_u[l]);
				vr[x] = clip8(vr[x] - lut_v[l]);
			}
		}
	logo_planar(y, u, v, w, h, w / 2);
	if (tj3CompressFromYUVPlanes8(tj, planes, w, NULL, h, &jbuf, &jsz) < 0) {
		fprintf(stderr, "jpeg: %s\n", tj3GetErrorStr(tj));
		return 0;
	}
	stat_ms += (now_s() - t0) * 1000;
	stat_n++;
	return jsz;
}

/* Captura sólo para la red: MJPEG 640x480 */
static void net_cap_start(void)
{
	if (cap_active)
		return;
	cur_fmt = &fmts[0];
	cur_frame = &fmts[0].frames[0];
	mjpeg_alloc(cur_frame->w, cur_frame->h);
	cap_start();
	cap_active = 1;
	next_net = 0;
	cap_t0 = now_s();
	fprintf(stderr, "captura para la red %dx%d\n", cur_frame->w, cur_frame->h);
}

static void net_cap_stop(void)
{
	if (!cap_active || streaming || net_wanted())
		return;
	cap_stop();
	cap_active = 0;
	fprintf(stderr, "captura para la red detenida\n");
}

static void stream_on(void)
{
	if (streaming)
		return;
	if (cap_active) {		/* la red tenía la captura: el USB manda */
		cap_stop();
		cap_active = 0;
	}
	fill_ctrl(&commit, commit.bFormatIndex, commit.bFrameIndex);
	cur_fmt = &fmts[commit.bFormatIndex - 1];
	cur_frame = &cur_fmt->frames[commit.bFrameIndex - 1];
	frame_size = cur_frame->w * cur_frame->h * cur_fmt->bpp / 8;
	if (cur_fmt->fourcc == V4L2_PIX_FMT_MJPEG)
		mjpeg_alloc(cur_frame->w, cur_frame->h);
	uvc_start();
	cap_start();
	cap_active = 1;
	cap_t0 = now_s();
	streaming = 1;
	frames_in = frames_out = 0;
	last_done = time(NULL);
	next_send = 0;
	fprintf(stderr, "streaming %.4s %dx%d\n", (const char *)&cur_fmt->fourcc,
		cur_frame->w, cur_frame->h);
}

static void stream_off(void)
{
	if (!streaming)
		return;
	cap_stop();
	uvc_stop();
	cap_active = 0;
	streaming = 0;
	fprintf(stderr, "stream detenido (cuadros: %lu capturados, %lu enviados)\n",
		frames_in, frames_out);
	if (net_wanted())
		net_cap_start();
}

static void client_close(int i)
{
	close(cli[i].fd);
	cli[i].fd = -1;
	net_cap_stop();
}

static void http_send_frame(size_t n)
{
	char hdr[160];
	int i, hl;

	for (i = 0; i < MAXCLI; i++) {
		if (cli[i].fd <= 0 || cli[i].mode == CLI_REQ)
			continue;
		/* fotos: esperar a que la exposición automática se estabilice */
		if (cli[i].mode == CLI_SNAP && now_s() - cap_t0 < 2.0)
			continue;
		if (cli[i].mode == CLI_STREAM)
			hl = snprintf(hdr, sizeof(hdr), "--frame\r\nContent-Type: image/jpeg\r\n"
				      "Content-Length: %zu\r\n\r\n", n);
		else
			hl = snprintf(hdr, sizeof(hdr), "HTTP/1.0 200 OK\r\nContent-Type: image/jpeg\r\n"
				      "Content-Length: %zu\r\nCache-Control: no-cache\r\n\r\n", n);
		if (send(cli[i].fd, hdr, hl, MSG_NOSIGNAL) != hl ||
		    send(cli[i].fd, jbuf, n, MSG_NOSIGNAL) != (ssize_t)n ||
		    (cli[i].mode == CLI_STREAM && send(cli[i].fd, "\r\n", 2, MSG_NOSIGNAL) != 2) ||
		    cli[i].mode == CLI_SNAP)
			client_close(i);
	}
}

/* Cuadro listo en CSI: enviarlo al USB y/o a la red */
static void handle_capture(void)
{
	struct v4l2_plane pl[MAXPLANES];
	struct v4l2_buffer b = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE,
		.memory = V4L2_MEMORY_MMAP, .m.planes = pl, .length = cap_planes };
	int i = NBUF, p, mjpeg, want_usb, want_net, want_rec;
	double t;
	size_t jsz = 0;

	if (ioctl(cap_fd, VIDIOC_DQBUF, &b) < 0)
		return;
	frames_in++;
	t = now_s();
	stat_in++;
	if (t - stat_t0 >= 10) {
		if (stat_t0 > 0)
			fprintf(stderr, "stats: sensor %.1f fps, JPEG %.1f/s (%.1f ms c/u -> capacidad %.0f fps)\n",
				stat_in / (t - stat_t0), stat_n / (t - stat_t0),
				stat_n ? stat_ms / stat_n : 0, stat_n ? 1000 / (stat_ms / stat_n) : 0);
		stat_t0 = t; stat_in = stat_n = 0; stat_ms = 0;
	}
	mjpeg = cur_fmt->fourcc == V4L2_PIX_FMT_MJPEG;
	want_usb = 0;
	if (streaming && t >= next_send) {	/* no saturar el USB */
		for (i = 0; i < NBUF; i++)
			if (uvc_free[i])
				break;
		want_usb = i < NBUF;
	}
	want_net = mjpeg && t >= next_net && clients_wanted();
	want_rec = mjpeg && rec_on && t >= next_rec;
	if (mjpeg && (want_usb || want_net || want_rec || wbcal_iter || (qr_scan && t >= qr_next))) {
		jsz = encode_jpeg(b.index);
		if (!jsz)
			want_usb = want_net = want_rec = 0;
	}
	if (want_rec) {
		rec_frame(jbuf, jsz);
		next_rec = t + 1.0 / rec_fps;
	}
	if (want_usb) {
		struct v4l2_buffer u = { .type = V4L2_BUF_TYPE_VIDEO_OUTPUT,
			.memory = V4L2_MEMORY_MMAP, .index = i };
		unsigned char *dst = uvc_buf[i].mem[0];
		size_t used = 0;

		if (mjpeg) {
			used = jsz < uvc_buf[i].len[0] ? jsz : uvc_buf[i].len[0];
			memcpy(dst, jbuf, used);
		} else {
			for (p = 0; p < cap_planes; p++) {
				size_t n = pl[p].bytesused ? pl[p].bytesused : cap_buf[b.index].len[p];
				if (used + n > uvc_buf[i].len[0])
					n = uvc_buf[i].len[0] - used;
				memcpy(dst + used, cap_buf[b.index].mem[p], n);
				used += n;
			}
			qr_try(dst, cur_frame->w, cur_frame->h, cur_fmt->fourcc == V4L2_PIX_FMT_YUYV);
			if (cur_fmt->fourcc == V4L2_PIX_FMT_YUYV) {
				wbcal_frame(dst, NULL, NULL, cur_frame->w, cur_frame->h, 2);
				tint_auto_step(dst, NULL, NULL, cur_frame->w, cur_frame->h, 2);
			} else {
				wbcal_frame(dst, dst + cur_frame->w * cur_frame->h, NULL,
					    cur_frame->w, cur_frame->h, 1);
				tint_auto_step(dst, dst + cur_frame->w * cur_frame->h, NULL,
					       cur_frame->w, cur_frame->h, 1);
			}
			if (tint_u || tint_v) {
				int w = cur_frame->w, h = cur_frame->h, x, yy;
				if (cur_fmt->fourcc == V4L2_PIX_FMT_YUYV) {
					for (x = 0; x + 3 < (int)used; x += 4) {	/* Y0 U Y1 V */
						int l = dst[x];
						dst[x + 1] = clip8(dst[x + 1] - lut_u[l]);
						dst[x + 3] = clip8(dst[x + 3] - lut_v[l]);
					}
				} else {				/* NV12: Y + UV intercalado */
					unsigned char *uvp = dst + w * h;
					for (yy = 0; yy < h / 2; yy++)
						for (x = 0; x < w / 2; x++) {
							int l = dst[(2 * yy) * w + 2 * x], c = yy * w + 2 * x;
							uvp[c] = clip8(uvp[c] - lut_u[l]);
							uvp[c + 1] = clip8(uvp[c + 1] - lut_v[l]);
						}
				}
			}
		}
		if (!mjpeg) {
			if (cur_fmt->fourcc == V4L2_PIX_FMT_YUYV)
				logo_yuyv(dst, cur_frame->w, cur_frame->h);
			else
				logo_nv12(dst, dst + cur_frame->w * cur_frame->h, cur_frame->w, cur_frame->h);
		}
		u.bytesused = used;
		if (ioctl(uvc_fd, VIDIOC_QBUF, &u) == 0) {
			uvc_free[i] = 0;
			frames_out++;
			next_send = t + cur_frame->interval / 1e7 * 0.95;
			if (!uvc_streamon) {
				enum v4l2_buf_type tt = V4L2_BUF_TYPE_VIDEO_OUTPUT;
				if (ioctl(uvc_fd, VIDIOC_STREAMON, &tt) == 0)
					uvc_streamon = 1;
			}
		}
	}
	if (want_net) {
		http_send_frame(jsz);
		next_net = t + 0.066;		/* red: hasta ~15 fps */
	}
	ioctl(cap_fd, VIDIOC_QBUF, &b);
}

static const char html_page[] =
	"HTTP/1.0 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n\r\n"
	"<!doctype html><html><head><meta name=viewport content='width=device-width'>"
	"<title>Jesurun HD2</title><style>body{margin:0;background:#111;color:#ccc;"
	"font-family:sans-serif;text-align:center}img{max-width:100%}</style></head>"
	"<body><img src='/stream'><p>Jesurun HD2 &middot; <a href='/snapshot.jpg'>foto</a></p>"
	"</body></html>";

static void http_init(void)
{
	struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(http_port) };
	int one = 1, i;

	for (i = 0; i < MAXCLI; i++)
		cli[i].fd = -1;
	http_fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
	setsockopt(http_fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	if (bind(http_fd, (void *)&a, sizeof(a)) < 0 || listen(http_fd, 4) < 0) {
		perror("http");
		close(http_fd);
		http_fd = -1;
		return;
	}
	fprintf(stderr, "servidor MJPEG en el puerto %d\n", http_port);
}

static void http_accept(void)
{
	struct timeval tv = { .tv_sec = 0, .tv_usec = 300000 };
	int fd = accept(http_fd, NULL, NULL), i, sb = 262144;

	if (fd < 0)
		return;
	for (i = 0; i < MAXCLI; i++)
		if (cli[i].fd < 0)
			break;
	if (i == MAXCLI) {
		close(fd);
		return;
	}
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
	setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &sb, sizeof(sb));
	cli[i].fd = fd;
	cli[i].mode = CLI_REQ;
	cli[i].rlen = 0;
}

static void http_read(int i)
{
	struct client *c = &cli[i];
	int n = recv(c->fd, c->req + c->rlen, sizeof(c->req) - 1 - c->rlen, MSG_DONTWAIT);

	if (n <= 0) {
		client_close(i);
		return;
	}
	if (c->mode != CLI_REQ)		/* datos extra de un cliente en stream: ignorar */
		return;
	c->rlen += n;
	c->req[c->rlen] = 0;
	if (!strstr(c->req, "\r\n\r\n") && c->rlen < (int)sizeof(c->req) - 1)
		return;
	if (auth_b64[0]) {
		char want[160];
		snprintf(want, sizeof(want), "Authorization: Basic %s", auth_b64);
		if (!strstr(c->req, want)) {
			const char *m = "HTTP/1.0 401 Unauthorized\r\n"
				"WWW-Authenticate: Basic realm=\"Jesurun HD2\"\r\n\r\nSe requiere contraseña\n";
			send(c->fd, m, strlen(m), MSG_NOSIGNAL);
			client_close(i);
			return;
		}
	}
	if (!strncmp(c->req, "GET /stream", 11) || !strncmp(c->req, "GET /snapshot", 13)) {
		if (streaming && cur_fmt->fourcc != V4L2_PIX_FMT_MJPEG) {
			const char *m = "HTTP/1.0 503 Service Unavailable\r\n\r\n"
					"La webcam USB está en uso en formato sin comprimir\n";
			send(c->fd, m, strlen(m), MSG_NOSIGNAL);
			client_close(i);
			return;
		}
		if (c->req[5] == 's' && c->req[6] == 't') {
			const char *h = "HTTP/1.0 200 OK\r\nCache-Control: no-cache\r\n"
				"Content-Type: multipart/x-mixed-replace; boundary=frame\r\n\r\n";
			send(c->fd, h, strlen(h), MSG_NOSIGNAL);
			c->mode = CLI_STREAM;
		} else {
			c->mode = CLI_SNAP;
		}
		if (!cap_active)
			net_cap_start();
		return;
	}
	send(c->fd, html_page, sizeof(html_page) - 1, MSG_NOSIGNAL);
	client_close(i);
}

static void handle_uvc_done(void)
{
	struct v4l2_buffer u = { .type = V4L2_BUF_TYPE_VIDEO_OUTPUT,
		.memory = V4L2_MEMORY_MMAP };

	while (ioctl(uvc_fd, VIDIOC_DQBUF, &u) == 0) {
		uvc_free[u.index] = 1;
		last_done = time(NULL);
	}
}

/* ---------- controles ---------- */
static void put_val(struct uvc_request_data *r, int size, int v)
{
	r->data[0] = v & 0xff;
	if (size > 1)
		r->data[1] = (v >> 8) & 0xff;
	r->length = size;
}

static void handle_vc_request(const struct usb_ctrlrequest *req, struct uvc_request_data *resp)
{
	int entity = req->wIndex >> 8, cs = req->wValue >> 8, i;
	const struct ctrl *c = NULL;
	struct v4l2_queryctrl q;
	struct v4l2_control vc;

	for (i = 0; i < NCTRLS; i++)
		if (ctrls[i].entity == entity && ctrls[i].selector == cs)
			c = &ctrls[i];
	if (!c || sensor_fd < 0)
		return;		/* STALL */
	memset(&q, 0, sizeof(q));
	q.id = c->cid;
	if (ioctl(sensor_fd, VIDIOC_QUERYCTRL, &q) < 0)
		return;

	switch (req->bRequest) {
	case UVC_SET_CUR:
		pending_ctrl = c;
		resp->length = c->size;
		break;
	case UVC_GET_CUR:
		vc.id = c->cid;
		if (ioctl(sensor_fd, VIDIOC_G_CTRL, &vc) < 0)
			return;
		put_val(resp, c->size, vc.value);
		break;
	case UVC_GET_MIN: put_val(resp, c->size, q.minimum); break;
	case UVC_GET_MAX: put_val(resp, c->size, q.maximum); break;
	case UVC_GET_RES: put_val(resp, c->size, q.step ? q.step : 1); break;
	case UVC_GET_DEF: put_val(resp, c->size, q.default_value); break;
	case UVC_GET_LEN: put_val(resp, 2, c->size); break;
	case UVC_GET_INFO: put_val(resp, 1, 0x03); break;
	}
}

static void handle_vs_request(const struct usb_ctrlrequest *req, struct uvc_request_data *resp)
{
	unsigned cs = req->wValue >> 8;
	struct uvc_streaming_control *c = (void *)resp->data;

	if (cs != UVC_VS_PROBE_CONTROL && cs != UVC_VS_COMMIT_CONTROL)
		return;
	switch (req->bRequest) {
	case UVC_SET_CUR:
		pending_cs = cs;
		resp->length = sizeof(*c);
		break;
	case UVC_GET_CUR:
		*c = cs == UVC_VS_PROBE_CONTROL ? probe : commit;
		resp->length = sizeof(*c);
		break;
	case UVC_GET_MIN:
	case UVC_GET_DEF:
		fill_ctrl(c, probe.bFormatIndex, 1);
		resp->length = sizeof(*c);
		break;
	case UVC_GET_MAX:
		fill_ctrl(c, probe.bFormatIndex, fmts[probe.bFormatIndex - 1].nframes);
		resp->length = sizeof(*c);
		break;
	case UVC_GET_RES:
		memset(c, 0, sizeof(*c));
		resp->length = sizeof(*c);
		break;
	case UVC_GET_LEN: put_val(resp, 2, sizeof(*c)); break;
	case UVC_GET_INFO: put_val(resp, 1, 0x03); break;
	}
}

static void handle_setup(const struct usb_ctrlrequest *req, struct uvc_request_data *resp)
{
	resp->length = -EL2HLT;		/* por defecto: STALL */
	if ((req->bRequestType & USB_TYPE_MASK) != USB_TYPE_CLASS)
		return;
	if ((req->wIndex & 0xff) == 0)
		handle_vc_request(req, resp);
	else
		handle_vs_request(req, resp);
}

static void handle_data(const struct uvc_request_data *data)
{
	if (pending_ctrl) {
		struct v4l2_control vc = { .id = pending_ctrl->cid };
		vc.value = data->data[0];
		if (pending_ctrl->size > 1)
			vc.value |= data->data[1] << 8;
		if (pending_ctrl->cid == V4L2_CID_BRIGHTNESS)
			vc.value = (short)vc.value;
		if (ioctl(sensor_fd, VIDIOC_S_CTRL, &vc) < 0)
			perror("S_CTRL");
		pending_ctrl = NULL;
		return;
	}
	if (pending_cs) {
		const struct uvc_streaming_control *in = (const void *)data->data;
		struct uvc_streaming_control *t =
			pending_cs == UVC_VS_COMMIT_CONTROL ? &commit : &probe;
		fill_ctrl(t, in->bFormatIndex, in->bFrameIndex);
		if (bulk && pending_cs == UVC_VS_COMMIT_CONTROL) {
			stream_off();
			stream_on();
		}
		pending_cs = 0;
	}
}

static void handle_event(void)
{
	struct v4l2_event ev;
	struct uvc_event *uev = (void *)&ev.u.data;
	struct uvc_request_data resp;

	if (ioctl(uvc_fd, VIDIOC_DQEVENT, &ev) < 0)
		return;
	memset(&resp, 0, sizeof(resp));
	switch (ev.type) {
	case UVC_EVENT_CONNECT:
		fprintf(stderr, "host conectado\n");
		return;
	case UVC_EVENT_DISCONNECT:
		fprintf(stderr, "host desconectado\n");
		stream_off();
		return;
	case UVC_EVENT_SETUP:
		handle_setup(&uev->req, &resp);
		ioctl(uvc_fd, UVCIOC_SEND_RESPONSE, &resp);
		return;
	case UVC_EVENT_DATA:
		handle_data(&uev->data);
		return;
	case UVC_EVENT_STREAMON:
		stream_on();
		return;
	case UVC_EVENT_STREAMOFF:
		stream_off();
		return;
	}
}

static void on_signal(int sig)
{
	if (sig == SIGHUP)
		want_reload = 1;
	else if (sig == SIGUSR1)
		want_calib = 1;
	else if (sig == SIGUSR2)
		want_wbcal = 1;
}

int main(int argc, char **argv)
{
	int opt, n;
	struct v4l2_event_subscription sub = { 0 };
	unsigned types[] = { UVC_EVENT_CONNECT, UVC_EVENT_DISCONNECT, UVC_EVENT_SETUP,
			     UVC_EVENT_DATA, UVC_EVENT_STREAMON, UVC_EVENT_STREAMOFF };

	while ((opt = getopt(argc, argv, "m:b:q:p:")) != -1) {
		if (opt == 'p')
			http_port = atoi(optarg);
		if (opt == 'q')
			jpeg_quality = atoi(optarg);
		if (opt == 'm')
			maxpacket = atoi(optarg);
		if (opt == 'b') {
			bulk = 1;
			maxpacket = atoi(optarg);	/* dwMaxPayloadTransferSize */
		}
	}
	fill_ctrl(&probe, 1, 1);
	commit = probe;

	tj = tj3Init(TJINIT_COMPRESS);
	tj3Set(tj, TJPARAM_QUALITY, jpeg_quality);
	tj3Set(tj, TJPARAM_SUBSAMP, TJSAMP_420);
	tj3Set(tj, TJPARAM_FASTDCT, 1);
	tj3Set(tj, TJPARAM_NOREALLOC, 1);	/* comprimir directo en el búfer UVC */

	cap_fd = open_by_name("video", "sun4i_csi");
	uvc_fd = open_by_name("video", "musb");
	sensor_fd = open_by_name("v4l-subdev", "s5k4ec");
	csi_sd_fd = open_by_name("v4l-subdev", "sun4i");
	if (cap_fd < 0 || uvc_fd < 0) {
		fprintf(stderr, "no encuentro CSI (%d) o gadget UVC (%d)\n", cap_fd, uvc_fd);
		return 1;
	}
	if (sensor_fd < 0)
		fprintf(stderr, "aviso: sin subdev del sensor (sin controles ni 720p)\n");

	for (n = 0; n < (int)(sizeof(types) / sizeof(types[0])); n++) {
		sub.type = types[n];
		if (ioctl(uvc_fd, VIDIOC_SUBSCRIBE_EVENT, &sub) < 0)
			die("SUBSCRIBE_EVENT");
	}
	fprintf(stderr, "uvc-bridge listo (%s %d)\n", bulk ? "bulk payload" : "isoc maxpacket", maxpacket);

	signal(SIGPIPE, SIG_IGN);
	signal(SIGHUP, on_signal);		/* recargar camera.conf */
	signal(SIGUSR1, on_signal);		/* calibrar el tinte con el próximo cuadro */
	signal(SIGUSR2, on_signal);		/* calibrar el balance de blancos (algo blanco a la vista) */
	http_init();

	for (;;) {
		struct pollfd p[3 + MAXCLI];
		int np = 0, i, cidx[MAXCLI], ncl = 0, ic = -1, ih = -1;

		p[np++] = (struct pollfd){ .fd = uvc_fd, .events = POLLPRI | (streaming ? POLLOUT : 0) };
		if (cap_active) {
			ic = np;
			p[np++] = (struct pollfd){ .fd = cap_fd, .events = POLLIN };
		}
		if (http_fd >= 0) {
			ih = np;
			p[np++] = (struct pollfd){ .fd = http_fd, .events = POLLIN };
		}
		for (i = 0; i < MAXCLI; i++)
			if (cli[i].fd > 0) {
				cidx[ncl++] = i;
				p[np++] = (struct pollfd){ .fd = cli[i].fd, .events = POLLIN };
			}
		{
			static double qr_check;
			if (now_s() >= qr_check) {
				int was = qr_scan;
				qr_check = now_s() + 2;
				qr_update_state();
				if (qr_scan != was)
					fprintf(stderr, "wifi-qr: escaneo %s\n", qr_scan ? "activo" : "detenido");
				if (qr_scan && !cap_active && !streaming)
					net_cap_start();
				if (!qr_scan)
					net_cap_stop();
			}
		}
		if (want_wbcal) {
			want_wbcal = 0;
			wbcal_start();
			if (!cap_active && !streaming)
				net_cap_start();
		}
		if (!wbcal_iter && !streaming && cap_active && !net_wanted())
			net_cap_stop();
		if (want_reload) {
			want_reload = 0;
			conf_load();
			if (!rec_on)
				avi_close();
			if (net_wanted() && !cap_active && !streaming)
				net_cap_start();
			net_cap_stop();
		}
		if (poll(p, np, 1000) < 0) {
			if (errno == EINTR)
				continue;
			die("poll");
		}
		if (p[0].revents & POLLPRI)
			handle_event();
		if (streaming && (p[0].revents & POLLOUT))
			handle_uvc_done();
		if (ic >= 0 && cap_active && (p[ic].revents & POLLIN))
			handle_capture();
		if (ih >= 0 && (p[ih].revents & POLLIN))
			http_accept();
		for (i = 0; i < ncl; i++) {
			int pi = np - ncl + i;
			if (cli[cidx[i]].fd > 0 && (p[pi].revents & (POLLIN | POLLHUP | POLLERR)))
				http_read(cidx[i]);
		}
		/* bulk: el host detiene el stream sin avisar; si no consume, parar */
		if (bulk && streaming && time(NULL) - last_done > 3)
			stream_off();
	}
}
