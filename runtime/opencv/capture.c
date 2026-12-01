// SPDX-License-Identifier: GPL-2.0-only
/* Small V4L2 RAW10 capture/CPU preview helper for the sagit IMX386 prototype. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

static volatile sig_atomic_t running = 1;
static void stop(int sig) { (void)sig; running = 0; }
static int ctl(int fd, unsigned long req, void *p) {
    int ret;
    do { ret = ioctl(fd, req, p); } while (ret < 0 && errno == EINTR && running);
    return ret;
}
static int control(int fd, uint32_t id, int value) {
    struct v4l2_control c = {.id=id, .value=value};
    return ctl(fd, VIDIOC_S_CTRL, &c);
}
static int write_all(const void *p, size_t n) {
    const unsigned char *b = p;
    while (n && running) {
        ssize_t r = write(STDOUT_FILENO, b, n);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return -1;
        n -= r; b += r;
    }
    return n ? -1 : 0;
}
static unsigned int sample(const unsigned char *raw, int stride, int x, int y) {
    const unsigned char *p = raw + (size_t)y * stride + (x / 4) * 5;
    return ((unsigned int)p[x % 4] << 2) | ((p[4] >> ((x % 4) * 2)) & 3);
}
static int bounded(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }
static int linear(unsigned int v) { return v > 64 ? (int)v - 64 : 0; }

struct autofocus {
    int fd, busy, phase, position, end, step, wait, best;
    double score, baseline;
};
static double sharpness(const unsigned char *raw, int stride, int w, int h) {
    double edge=0, light=0; unsigned int n=0;
    for (int y=(h/4)&~1;y<h*3/4-4;y+=4)
        for(int x=(w/4)&~1;x<w*3/4-4;x+=4) {
            double a=linear(sample(raw,stride,x+1,y));
            double b=linear(sample(raw,stride,x+3,y));
            double c=linear(sample(raw,stride,x+1,y+2));
            edge+=(a-b)*(a-b)+(a-c)*(a-c);light+=a;n++;
        }
    double mean=light/(n?n:1);
    return edge/(n?n:1)/fmax(mean*mean,1.);
}
static int focus_position(struct autofocus *af, int position) {
    if(control(af->fd,V4L2_CID_FOCUS_ABSOLUTE,position)<0) return -1;
    af->position=position;af->wait=6;return 0;
}
static int focus_begin(struct autofocus *af, const unsigned char *raw, int stride, int w, int h) {
    if(af->fd<0) return 0;
    af->busy=1;af->phase=0;af->end=1023;af->step=64;af->score=-1.;af->best=240;
    af->baseline=sharpness(raw,stride,w,h);
    fprintf(stderr,"AF start: baseline=%.6f\n",af->baseline);
    return focus_position(af,0);
}
static int focus_frame(struct autofocus *af, const unsigned char *raw, int stride, int w, int h) {
    if(!af->busy || --af->wait>0) return 0;
    if(af->phase==2) {
        af->busy=0;
        fprintf(stderr,"AF complete: position=%d score=%.6f baseline=%.6f\n",af->best,af->score,af->baseline);
        return 0;
    }
    double score=sharpness(raw,stride,w,h);
    fprintf(stderr,"AF sample: position=%d score=%.6f\n",af->position,score);
    if(score>af->score) {af->score=score;af->best=af->position;}
    if(af->position<af->end) return focus_position(af,bounded(af->position+af->step,0,af->end));
    if(af->phase==0) {
        af->phase=1;af->step=16;af->end=bounded(af->best+64,0,1023);
        int begin=bounded(af->best-64,0,1023);
        af->score=-1.;return focus_position(af,begin);
    }
    af->phase=2;return focus_position(af,af->best);
}

/* RGGB, black subtraction, grey-world AWB and display gamma. These are a
 * simple software ISP, not the original vendor's calibrated processing. */
static void balance(const unsigned char *raw, int stride, int w, int h,
                    double gain[3], double *mean) {
    double sum[3] = {0,0,0}; unsigned int count = 0;
    for (int y = h/8 & ~1; y < h-h/8-1; y += 16)
        for (int x = w/8 & ~1; x < w-w/8-1; x += 16) {
            sum[0] += linear(sample(raw,stride,x,y));
            sum[1] += (linear(sample(raw,stride,x+1,y)) + linear(sample(raw,stride,x,y+1))) / 2.;
            sum[2] += linear(sample(raw,stride,x+1,y+1)); count++;
        }
    *mean = sum[1] / (count ? count : 1);
    gain[0] = fmin(4.,fmax(.5, sum[1]/fmax(sum[0],1.)));
    gain[1] = 1.;
    gain[2] = fmin(4.,fmax(.5, sum[1]/fmax(sum[2],1.)));
}
static unsigned char *render(const unsigned char *raw, int stride, int w, int h,
                             int step, const double gain[3], int *ow, int *oh) {
    /* Clockwise 90 degrees: user verified the initial CCW preview needed
     * an additional 180-degree rotation. Apply equally to preview and JPEG.
     */
    int rw=w/step, rh=h/step;
    *ow=rh; *oh=rw;
    unsigned char *rgb=malloc((size_t)rw*rh*3);
    if (!rgb) return NULL;
    unsigned char lut[3][1024];
    for (int c=0;c<3;c++) for (int i=0;i<1024;i++)
        lut[c][i]=(unsigned char)lrint(255.*pow(fmin(1.,linear(i)*gain[c]/959.),1./2.2));
    for (int y=0;y<rh;y++) for (int x=0;x<rw;x++) {
        int sx=x*step, sy=y*step;
        unsigned int val[3];
        if (step >= 2) {
            val[0]=sample(raw,stride,sx,sy);
            val[1]=(sample(raw,stride,sx+1,sy)+sample(raw,stride,sx,sy+1))/2;
            val[2]=sample(raw,stride,sx+1,sy+1);
        } else {
            /* Bilinear interpolation at full sensor resolution. */
            int xm=bounded(sx-1,0,w-1), xp=bounded(sx+1,0,w-1);
            int ym=bounded(sy-1,0,h-1), yp=bounded(sy+1,0,h-1);
            unsigned int center=sample(raw,stride,sx,sy);
            if (!(sy&1) && !(sx&1)) {
                val[0]=center;
                val[1]=(sample(raw,stride,xm,sy)+sample(raw,stride,xp,sy)+sample(raw,stride,sx,ym)+sample(raw,stride,sx,yp))/4;
                val[2]=(sample(raw,stride,xm,ym)+sample(raw,stride,xp,ym)+sample(raw,stride,xm,yp)+sample(raw,stride,xp,yp))/4;
            } else if ((sy&1) && (sx&1)) {
                val[2]=center;
                val[1]=(sample(raw,stride,xm,sy)+sample(raw,stride,xp,sy)+sample(raw,stride,sx,ym)+sample(raw,stride,sx,yp))/4;
                val[0]=(sample(raw,stride,xm,ym)+sample(raw,stride,xp,ym)+sample(raw,stride,xm,yp)+sample(raw,stride,xp,yp))/4;
            } else {
                val[1]=center;
                val[(sy&1)?2:0]=(sample(raw,stride,xm,sy)+sample(raw,stride,xp,sy))/2;
                val[(sy&1)?0:2]=(sample(raw,stride,sx,ym)+sample(raw,stride,sx,yp))/2;
            }
        }
        unsigned char *dst=rgb+((size_t)x*rh+(rh-1-y))*3;
        for (int c=0;c<3;c++) dst[c]=lut[c][val[c]];
    }
    return rgb;
}
static int emit(const unsigned char *raw,int stride,int w,int h,int step,
                const double gain[3],uint32_t kind,uint32_t seq,uint32_t exposure) {
    int ow,oh; unsigned char *rgb=render(raw,stride,w,h,step,gain,&ow,&oh);
    if (!rgb) return -1;
    uint32_t header[7]={0x4636494d,kind,(uint32_t)ow,(uint32_t)oh,(uint32_t)(ow*oh*3),seq,(uint32_t)exposure};
    int ret=write_all(header,sizeof(header));
    if (!ret) ret=write_all(rgb,(size_t)ow*oh*3);
    free(rgb); return ret;
}
int main(int argc,char **argv) {
    int fd=-1,sensor=-1,started=0,result=1;
    struct autofocus af={.fd=-1};
    void *maps[4]={NULL}; size_t lengths[4]={0};
    struct v4l2_format fmt={.type=V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE};
    enum v4l2_buf_type type=fmt.type;
    int w=argc>1?atoi(argv[1]):2016, h=argc>2?atoi(argv[2]):1508;
    if (!((w==2016 && h==1508)||(w==4032 && h==3016))) {
        fprintf(stderr,"Unsupported IMX386 mode\n");return 2;
    }
    signal(SIGTERM,stop);signal(SIGINT,stop);signal(SIGPIPE,SIG_IGN);
    char video_path[64];
    FILE *media = popen("media-ctl -e msm_vfe0_video0", "r");
    if (!media) {
        perror("Resolve IMX386 capture device");
        goto done;
    }
    const int found = fgets(video_path, sizeof(video_path), media) != NULL;
    if (pclose(media) != 0 || !found) {
        fprintf(stderr, "Could not resolve the IMX386 capture device\n");
        goto done;
    }
    video_path[strcspn(video_path, "\r\n")] = '\0';
    fd=open(video_path,O_RDWR|O_NONBLOCK|O_CLOEXEC);
    sensor=open(argc>3?argv[3]:"/dev/v4l-subdev19",O_RDWR|O_CLOEXEC);
    if (fd<0 || sensor<0) { perror("Open camera");goto done; }
    if(argc>4) {
        af.fd=open(argv[4],O_RDWR|O_CLOEXEC);
        if(af.fd<0) {perror("Open focus lens");goto done;}
    }
    fmt.fmt.pix_mp.width=w;fmt.fmt.pix_mp.height=h;
    fmt.fmt.pix_mp.pixelformat=v4l2_fourcc('p','R','A','A');fmt.fmt.pix_mp.field=V4L2_FIELD_NONE;
    if (ctl(fd,VIDIOC_S_FMT,&fmt)<0 || fmt.fmt.pix_mp.pixelformat!=v4l2_fourcc('p','R','A','A') ||
        fmt.fmt.pix_mp.width!=(unsigned int)w || fmt.fmt.pix_mp.height!=(unsigned int)h || fmt.fmt.pix_mp.num_planes!=1) {
        fprintf(stderr,"Camera RAW10 format negotiation failed\n");goto done;
    }
    int stride=fmt.fmt.pix_mp.plane_fmt[0].bytesperline;
    struct v4l2_requestbuffers req={.count=4,.type=type,.memory=V4L2_MEMORY_MMAP};
    if (ctl(fd,VIDIOC_REQBUFS,&req)<0 || req.count<2 || req.count>4) {perror("Camera buffers");goto done;}
    for (unsigned int i=0;i<req.count;i++) {
        struct v4l2_plane plane={0};
        struct v4l2_buffer b={.index=i,.type=type,.memory=V4L2_MEMORY_MMAP,.length=1,.m.planes=&plane};
        if (ctl(fd,VIDIOC_QUERYBUF,&b)<0) {perror("Query buffer");goto done;}
        lengths[i]=plane.length;maps[i]=mmap(NULL,plane.length,PROT_READ|PROT_WRITE,MAP_SHARED,fd,plane.m.mem_offset);
        if (maps[i]==MAP_FAILED) {maps[i]=NULL;perror("Map buffer");goto done;}
        if (ctl(fd,VIDIOC_QBUF,&b)<0) {perror("Queue buffer");goto done;}
    }
    int exposure=w==2016?1600:2800, maxexp=w==2016?1682:3062, again=256, dgain=256;
    if (control(sensor,V4L2_CID_EXPOSURE,exposure)<0 ||
        control(sensor,V4L2_CID_ANALOGUE_GAIN,again)<0 ||
        control(sensor,V4L2_CID_DIGITAL_GAIN,256)<0) {perror("Set exposure");goto done;}
    if (ctl(fd,VIDIOC_STREAMON,&type)<0) {perror("Start camera");goto done;}
    started=1;uint32_t frames=0;int shot=0,focus_requested=0;
    fprintf(stderr,"IMX386 streaming %dx%d, RAW10 stride=%d\n",w,h,stride);
    while (running) {
        struct pollfd fds[2]={{fd,POLLIN|POLLERR,0},{STDIN_FILENO,POLLIN,0}};
        int ready=poll(fds,2,3000);
        if (ready<0 && errno==EINTR) continue;
        if (ready<=0 || (fds[0].revents&(POLLERR|POLLHUP))) {fprintf(stderr,"Camera frame timeout/error\n");goto done;}
        if (fds[1].revents&POLLIN) {char c; if(read(STDIN_FILENO,&c,1)==1) {if(c=='s')shot=1;if(c=='f')focus_requested=1;if(c=='q')break;}}
        if (!(fds[0].revents&POLLIN)) continue;
        struct v4l2_plane plane={0};
        struct v4l2_buffer b={.type=type,.memory=V4L2_MEMORY_MMAP,.length=1,.m.planes=&plane};
        if (ctl(fd,VIDIOC_DQBUF,&b)<0) {if(errno==EAGAIN)continue;perror("Dequeue");goto done;}
        if (b.index>=req.count || plane.bytesused<(unsigned int)(stride*h) || plane.data_offset || (b.flags&V4L2_BUF_FLAG_ERROR)) {
            fprintf(stderr,"Invalid camera frame\n");goto done;
        }
        double gain[3],mean;balance(maps[b.index],stride,w,h,gain,&mean);
        if(af.fd>=0 && (frames==60 || focus_requested) && !af.busy) {
            if(focus_begin(&af,maps[b.index],stride,w,h)<0) {perror("Begin autofocus");goto done;}
            focus_requested=0;
        }
        if(focus_frame(&af,maps[b.index],stride,w,h)<0) {perror("Autofocus");goto done;}
        /* Bounded AE using green photosites: exposure first, then analogue
         * gain. No charger, clock or supply controls are touched here. */
        if (!af.busy && frames%8==4) {
            double factor=fmin(2.,fmax(.5,180./fmax(mean,1.)));
            if (mean<140. || mean>240.) {
                double total=exposure*512./(512-again)*(dgain/256.)*factor;
                exposure=bounded((int)total,4,maxexp);
                again=bounded((int)lrint(512.-512./fmax(1.,total/exposure)),0,480);
                dgain=bounded((int)lrint(256.*total/exposure*(512-again)/512.),256,1024);
                if(control(sensor,V4L2_CID_EXPOSURE,exposure)<0 || control(sensor,V4L2_CID_ANALOGUE_GAIN,again)<0 ||
                   control(sensor,V4L2_CID_DIGITAL_GAIN,dgain)<0) {
                    perror("Automatic exposure");goto done;
                }
            }
        }
        if (frames>=4 && ((shot && !af.busy) || frames%3==0)) {
            int photo=shot && !af.busy;
            uint32_t status=(uint32_t)exposure | (af.busy?0x80000000u:0);
            int ret=emit(maps[b.index],stride,w,h,photo?1:(w==4032?4:2),gain,photo?2:1,b.sequence,status);
            if(photo)shot=0;
            if (ret<0) goto done;
        }
        frames++;
        if (ctl(fd,VIDIOC_QBUF,&b)<0) {perror("Requeue");goto done;}
    }
    result=0;
done:
    if (!running) result=0;
    if(started) ctl(fd,VIDIOC_STREAMOFF,&type);
    for(int i=0;i<4;i++) if(maps[i])munmap(maps[i],lengths[i]);
    if(sensor>=0)close(sensor);
    if(af.fd>=0)close(af.fd);
    if(fd>=0)close(fd);
    return result;
}
