// SPDX-License-Identifier: MIT
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <linux/videodev2.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define WIDTH 754
#define HEIGHT 1008
#define FPS 10

static unsigned char frame[WIDTH * HEIGHT * 2];

static int configure(int fd)
{
    enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
    struct v4l2_format format = {
        .type = type,
        .fmt.pix = {
            .width = WIDTH, .height = HEIGHT, .field = V4L2_FIELD_NONE,
            .pixelformat = V4L2_PIX_FMT_YUYV,
        },
    };
    struct v4l2_streamparm parameters = {
        .type = type,
        .parm.output.timeperframe = { .numerator = 1, .denominator = FPS },
    };

    if (ioctl(fd, VIDIOC_S_FMT, &format) < 0)
        return -1;
    if (format.fmt.pix.width != WIDTH || format.fmt.pix.height != HEIGHT ||
        format.fmt.pix.pixelformat != V4L2_PIX_FMT_YUYV ||
        format.fmt.pix.bytesperline != WIDTH * 2) {
        errno = EINVAL;
        return -1;
    }
    if (ioctl(fd, VIDIOC_S_PARM, &parameters) < 0)
        return -1;
    return ioctl(fd, VIDIOC_STREAMON, &type);
}

int main(void)
{
    /* Advertise the capture format before waiting for any real frames. */
    int fd = open("/dev/video0", O_RDWR | O_CLOEXEC);
    if (fd < 0 || configure(fd) < 0) {
        perror("Configure OpenCV loopback output");
        return 1;
    }
    if (puts("ready") == EOF || fflush(stdout) == EOF)
        return 1;

    size_t size;
    while ((size = fread(frame, 1, sizeof(frame), stdin)) == sizeof(frame)) {
        ssize_t written;
        do {
            written = write(fd, frame, sizeof(frame));
        } while (written < 0 && errno == EINTR);
        if (written != sizeof(frame)) {
            if (written >= 0)
                errno = EIO;
            perror("Write OpenCV loopback frame");
            return 1;
        }
    }
    close(fd);
    if (size || ferror(stdin)) {
        fprintf(stderr, "Incomplete OpenCV loopback frame\n");
        return 1;
    }
    return 0;
}
