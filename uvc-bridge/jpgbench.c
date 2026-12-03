// SPDX-License-Identifier: GPL-2.0
/* jpgbench: captura NV12M del CSI y mide la compresión JPEG (libjpeg-turbo).
 * uso: jpgbench /dev/videoX ancho alto calidad N [salida.jpg] */
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <linux/videodev2.h>
#include <turbojpeg.h>

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }

int main(int argc, char **argv)
{
	enum v4l2_buf_type t = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
	struct v4l2_format f = { .type = t };
	struct v4l2_requestbuffers rb = { .count = 3, .type = t, .memory = V4L2_MEMORY_MMAP };
	int fd = open(argv[1], O_RDWR), w = atoi(argv[2]), h = atoi(argv[3]), q = atoi(argv[4]), n = atoi(argv[5]);
	void *mem[3][2];
	unsigned char *u = malloc(w * h / 4), *v = malloc(w * h / 4), *jpg = NULL;
	unsigned char *yc = malloc(w * h), *uvc = malloc(w * h / 2);
	size_t jsz = 0, total = 0;
	double tenc = 0, tconv = 0, t0;
	tjhandle tj = tj3Init(TJINIT_COMPRESS);
	int i, p, k;

	tj3Set(tj, TJPARAM_QUALITY, q);
	tj3Set(tj, TJPARAM_SUBSAMP, TJSAMP_420);
	tj3Set(tj, TJPARAM_FASTDCT, 1);
	f.fmt.pix_mp.width = w; f.fmt.pix_mp.height = h; f.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_NV12M;
	if (ioctl(fd, VIDIOC_S_FMT, &f) < 0) { perror("S_FMT"); return 1; }
	ioctl(fd, VIDIOC_REQBUFS, &rb);
	for (i = 0; i < 3; i++) {
		struct v4l2_plane pl[2];
		struct v4l2_buffer b = { .type = t, .memory = V4L2_MEMORY_MMAP, .index = i, .m.planes = pl, .length = 2 };
		ioctl(fd, VIDIOC_QUERYBUF, &b);
		for (p = 0; p < 2; p++)
			mem[i][p] = mmap(NULL, pl[p].length, PROT_READ, MAP_SHARED, fd, pl[p].m.mem_offset);
		ioctl(fd, VIDIOC_QBUF, &b);
	}
	ioctl(fd, VIDIOC_STREAMON, &t);
	for (k = 0; k < n + 5; k++) {
		struct v4l2_plane pl[2];
		struct v4l2_buffer b = { .type = t, .memory = V4L2_MEMORY_MMAP, .m.planes = pl, .length = 2 };
		struct pollfd pf = { .fd = fd, .events = POLLIN };
		const unsigned char *planes[3];
		const unsigned char *uv;
		if (poll(&pf, 1, 3000) <= 0) { fprintf(stderr, "timeout\n"); break; }
		ioctl(fd, VIDIOC_DQBUF, &b);
		if (k >= 5) {	/* descartar primeros cuadros (AE) */
			t0 = now();
			/* copia en bloque desde memoria sin caché, luego separar U/V en RAM normal */
			memcpy(yc, mem[b.index][0], w * h);
			memcpy(uvc, mem[b.index][1], w * h / 2);
			uv = uvc;
			for (i = 0; i < w * h / 4; i++) { u[i] = uv[2 * i]; v[i] = uv[2 * i + 1]; }
			tconv += now() - t0;
			planes[0] = yc; planes[1] = u; planes[2] = v;
			t0 = now();
			if (tj3CompressFromYUVPlanes8(tj, planes, w, NULL, h, &jpg, &jsz) < 0)
				fprintf(stderr, "tj: %s\n", tj3GetErrorStr(tj));
			tenc += now() - t0;
			total += jsz;
		}
		ioctl(fd, VIDIOC_QBUF, &b);
	}
	printf("%dx%d q%d: separar UV %.1f ms, JPEG %.1f ms/cuadro (max %.1f fps), tamaño medio %zu KB\n",
	       w, h, q, tconv / n * 1000, tenc / n * 1000, n / (tenc + tconv), total / n / 1024);
	if (argc > 6) { FILE *o = fopen(argv[6], "wb"); fwrite(jpg, 1, jsz, o); fclose(o); }
	return 0;
}
