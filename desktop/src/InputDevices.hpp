#pragma once
#define _GNU_SOURCE
#include <linux/input.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <cstdint>

// Power/volume hotkeys are not a typing keyboard. Check the kernel EV_KEY
// bitmap and require normal text keys before suppressing the touchscreen OSK.
static inline bool physicalTypingKeyboardPresent() {
  for(int event=0;event<64;event++){
    char path[40];snprintf(path,sizeof path,"/dev/input/event%d",event);
    int fd=open(path,O_RDONLY|O_NONBLOCK|O_CLOEXEC);
    if(fd<0)continue;
    unsigned long keys[(KEY_MAX+sizeof(unsigned long)*8)/(sizeof(unsigned long)*8)]={};
    const bool readable=ioctl(fd,EVIOCGBIT(EV_KEY,sizeof keys),keys)>=0;
    close(fd);
    const auto has=[&keys](int code){return (keys[code/(sizeof(unsigned long)*8)]>>(code%(sizeof(unsigned long)*8)))&1UL;};
    if(readable&&has(KEY_A)&&has(KEY_SPACE))return true;
  }
  return false;
}
