#include <fcntl.h>
#include <linux/uinput.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

static void event(int fd, unsigned type, unsigned code, int value)
{
    const struct input_event e = {.type=type, .code=code, .value=value};
    if (write(fd, &e, sizeof(e)) != sizeof(e)) {
        perror("write input event");
        _exit(3);
    }
}

int main(int argc, char **argv)
{
    const int parked = argc == 2 && strcmp(argv[1], "parked") == 0;
    int fd = open("/dev/uinput", O_WRONLY | O_CLOEXEC);
    if (fd < 0) { perror("open"); return 1; }
    struct uinput_setup setup = { .id={.bustype=BUS_USB,.vendor=0x10f5,.product=0x7055,.version=0x0111},
                                 .name="Orbiter qualification virtual flightstick" };
    if (ioctl(fd,UI_SET_EVBIT,EV_KEY) || ioctl(fd,UI_SET_EVBIT,EV_ABS)) return 2;
    for (int i=0;i<24;i++) {
        int code=i<8 ? BTN_0+i : BTN_TRIGGER+i-8;
        if (ioctl(fd,UI_SET_KEYBIT,code)) return 2;
    }
    for (int i=0;i<8;i++) {
        struct uinput_abs_setup axis={.code=i,.absinfo={.minimum=-1000,.maximum=1000}};
        if (parked) {
            static const int initial[8] = {850, 700, 750, 0, 0, 0, 1000, 0};
            axis.absinfo.value = initial[i];
        }
        if (ioctl(fd,UI_SET_ABSBIT,i) || ioctl(fd,UI_ABS_SETUP,&axis)) return 2;
    }
    for (int i=ABS_HAT0X;i<=ABS_HAT0Y;i++) {
        struct uinput_abs_setup axis={.code=i,.absinfo={.minimum=-1,.maximum=1}};
        if (ioctl(fd,UI_SET_ABSBIT,i) || ioctl(fd,UI_ABS_SETUP,&axis)) return 2;
    }
    if (ioctl(fd, UI_DEV_SETUP, &setup) || ioctl(fd, UI_DEV_CREATE)) {
        perror("create");
        return 2;
    }
    char node[64];
    if (ioctl(fd, UI_GET_SYSNAME(sizeof(node)), node) < 0)
        return 2;
    puts(node);
    fflush(stdout);
    unsigned type, code;
    int value;
    while (scanf("%u %u %d", &type, &code, &value) == 3) {
        event(fd,type,code,value);
        event(fd,EV_SYN,SYN_REPORT,0);
        puts("ok");
        fflush(stdout);
    }
    ioctl(fd,UI_DEV_DESTROY);
    close(fd);
}
