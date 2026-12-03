// Mide la velocidad de copia desde un búfer mmap del CSI vs memoria normal
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <linux/videodev2.h>
static double now(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec+t.tv_nsec/1e9;}
int main(int argc,char**argv){
	enum v4l2_buf_type t=V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
	struct v4l2_format f={.type=t}; struct v4l2_requestbuffers rb={.count=1,.type=t,.memory=V4L2_MEMORY_MMAP};
	struct v4l2_plane pl[1]; struct v4l2_buffer b={.type=t,.memory=V4L2_MEMORY_MMAP,.index=0,.m.planes=pl,.length=1};
	int fd=open(argv[1],O_RDWR),i; double t0; size_t n=640*480*2;
	f.fmt.pix_mp.width=640;f.fmt.pix_mp.height=480;f.fmt.pix_mp.pixelformat=V4L2_PIX_FMT_YUYV;
	ioctl(fd,VIDIOC_S_FMT,&f); if(ioctl(fd,VIDIOC_REQBUFS,&rb)<0){perror("REQBUFS");return 1;}
	ioctl(fd,VIDIOC_QUERYBUF,&b);
	void *csi=mmap(NULL,pl[0].length,PROT_READ,MAP_SHARED,fd,pl[0].m.mem_offset);
	void *a=malloc(n),*c=malloc(n); memset(a,1,n);
	t0=now(); for(i=0;i<20;i++){ memcpy(c,csi,n); __asm__ volatile("" ::: "memory"); } printf("CSI->RAM: %.1f MB/s\n",20*n/(now()-t0)/1e6);
	t0=now(); for(i=0;i<20;i++){ memcpy(c,a,n); __asm__ volatile("" ::: "memory"); } printf("RAM->RAM: %.1f MB/s\n",20*n/(now()-t0)/1e6);
	printf("chk %d\n",((volatile char*)c)[n-1]); return 0;}
