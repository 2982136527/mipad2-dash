#ifndef MIPAD_INPUT_H
#define MIPAD_INPUT_H

/*
 * Evdev single-contact input and pixel-based list scrolling.
 * Include after the application globals (PW/PH/LW/LH, page, touch fd,
 * list counts/offsets, orientation, scroll_vel/g_touch_down) and handle_tap.
 */
#include <math.h>
#include <time.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>
#ifndef MIPAD_INPUT_TEST
#include <linux/input.h>
#endif

#ifndef MIPAD_INPUT_TEST
#define MI_INPUT_IOCTL(fd, req, arg) ioctl((fd), (req), (arg))
#endif
#ifndef MI_INPUT_OPEN
#define MI_INPUT_OPEN(path, flags) open((path), (flags))
#endif
#ifndef MI_INPUT_CLOSE
#define MI_INPUT_CLOSE(fd) close((fd))
#endif

#define MI_INPUT_BITS_PER_LONG ((int)(sizeof(unsigned long) * 8))
#define MI_INPUT_WORDS(max_code) (((max_code) + MI_INPUT_BITS_PER_LONG) / MI_INPUT_BITS_PER_LONG)
#define MI_INPUT_BIT(bits, code) (((bits)[(code) / MI_INPUT_BITS_PER_LONG] >> ((code) % MI_INPUT_BITS_PER_LONG)) & 1UL)

/* Latest complete report and earliest UI-changing report this poll, CLOCK_MONOTONIC ns. */
static long long touch_sample_ns=0;
static long long touch_ui_sample_ns=0;

static int touch_x_min=0, touch_x_max=PW-1;
static int touch_y_min=0, touch_y_max=PH-1;
static int touch_abs_x_code=ABS_X, touch_abs_y_code=ABS_Y;
static int touch_use_mt=0, touch_has_slot=0, touch_has_tracking=0, touch_has_key=0;
static int touch_current_slot=0;
static int touch_raw_x=0, touch_raw_y=0;
static int touch_have_x=0, touch_have_y=0;
static int touch_contact=0;
static int touch_pending_contact_valid=0, touch_pending_contact=0;
static int touch_report_pos_changed=0;
static int touch_have_start=0, touch_scroll_eligible=0;
static int touch_dragging=0, touch_cancel_tap=0;
static float touch_start_x=0.0f, touch_start_y=0.0f;
static float touch_last_x=0.0f, touch_last_y=0.0f;
static float touch_total_x=0.0f, touch_total_y=0.0f;
static long long touch_down_ns=0, touch_last_motion_ns=0;
static float touch_current_lx=0.0f, touch_current_ly=0.0f;

static long long touch_clock_ns(void){
  struct timespec ts;
  if(clock_gettime(CLOCK_MONOTONIC,&ts)!=0) return touch_sample_ns;
  return (long long)ts.tv_sec*1000000000LL+ts.tv_nsec;
}

static long long touch_event_ns(const struct input_event *ev){
  long long ns=(long long)ev->time.tv_sec*1000000000LL+(long long)ev->time.tv_usec*1000LL;
  if(ns<=0) ns=touch_clock_ns();
  if(ns<touch_sample_ns) ns=touch_sample_ns;
  return ns;
}

static float touch_clampf(float v,float lo,float hi){
  if(v<lo) return lo;
  if(v>hi) return hi;
  return v;
}

static void touch_state_reset(void){
  touch_sample_ns=0; touch_ui_sample_ns=0;
  touch_current_slot=0;
  touch_raw_x=touch_raw_y=0;
  touch_have_x=touch_have_y=0;
  touch_contact=0;
  touch_pending_contact_valid=0;
  touch_pending_contact=0;
  touch_report_pos_changed=0;
  touch_have_start=0;
  touch_scroll_eligible=0;
  touch_dragging=0;
  touch_cancel_tap=0;
  touch_start_x=touch_start_y=0.0f;
  touch_last_x=touch_last_y=0.0f;
  touch_total_x=touch_total_y=0.0f;
  touch_down_ns=touch_last_motion_ns=0;
  touch_current_lx=touch_current_ly=0.0f;
  scroll_vel=0.0f;
  g_touch_down=0;
}

static int touch_map_point(float *lx,float *ly){
  if(!touch_have_x||!touch_have_y||touch_x_max<=touch_x_min||touch_y_max<=touch_y_min) return 0;
  float px=((float)(touch_raw_x-touch_x_min)*(float)(PW-1))/(float)(touch_x_max-touch_x_min);
  float py=((float)(touch_raw_y-touch_y_min)*(float)(PH-1))/(float)(touch_y_max-touch_y_min);
  px=touch_clampf(px,0.0f,(float)(PW-1));
  py=touch_clampf(py,0.0f,(float)(PH-1));
  float dx=px-(float)PW*0.5f, dy=py-(float)PH*0.5f;
  float scale=(g_scale>0.001f)?g_scale:1.0f;
  float rx=(dx*g_cos+dy*g_sin)/scale;
  float ry=(-dx*g_sin+dy*g_cos)/scale;
  *lx=touch_clampf(rx+(float)LW*0.5f,0.0f,(float)LW-1.0f);
  *ly=touch_clampf(ry+(float)LH*0.5f,0.0f,(float)LH-1.0f);
  return 1;
}

/* dy is positive when list content moves toward later items. */
static void scroll_by(float dy){
  if(!isfinite(dy)||dy==0.0f) return;
  if(page==5){
    float maxp=(float)(bv_cnt>13?bv_cnt-13:0)*96.0f;
    bv_spx=touch_clampf(bv_spx+dy,0.0f,maxp);
    bv_scroll=(int)floorf(bv_spx/96.0f);
    if(bv_scroll<0) bv_scroll=0;
  }else if(page==4){
    float maxrow=(float)(song_cnt>5?song_cnt-5:0);
    mu_off=touch_clampf(mu_off+dy/74.0f,0.0f,maxrow);
  }
}

/* Exact integration of v(t)=v0*exp(-t/tau), independent of frame cadence. */
static void scroll_tick(float dt){
  const float tau=0.32f;
  if(g_touch_down) return;
  if(page!=4 && page!=5){ scroll_vel=0.0f; return; }
  if(!isfinite(dt)||dt<=0.0f||!isfinite(scroll_vel)) return;
  if(fabsf(scroll_vel)<=0.015f){ scroll_vel=0.0f; return; }
  float decay=expf(-dt/tau);
  float delta=scroll_vel*(tau*1000.0f)*(1.0f-decay);
  float old=(page==5)?bv_spx:mu_off;
  scroll_by(delta);
  float now=(page==5)?bv_spx:mu_off;
  if(fabsf(now-old)<1e-6f){ scroll_vel=0.0f; return; }
  scroll_vel*=decay;
  if(fabsf(scroll_vel)<=0.015f) scroll_vel=0.0f;
}

static int touch_in_scroll_region(float x,float y){
  if(page==5) return x>=24.0f&&x<=568.0f&&y>=162.0f&&y<=1410.0f;
  if(page==4) return x>=38.0f&&x<=754.0f&&y>=1080.0f&&y<=1450.0f;
  return 0;
}

static void touch_begin_gesture(long long ns,float x,float y){
  touch_have_start=1;
  touch_start_x=touch_last_x=x;
  touch_start_y=touch_last_y=y;
  touch_total_x=touch_total_y=0.0f;
  touch_last_motion_ns=ns;
  touch_scroll_eligible=touch_in_scroll_region(x,y);
  touch_dragging=0;
  touch_cancel_tap=0;
  touch_current_lx=x;
  touch_current_ly=y;
}

static void touch_note_ui_change(long long ns){
  if(ns>0 && (!touch_ui_sample_ns || ns<touch_ui_sample_ns)) touch_ui_sample_ns=ns;
}

static void touch_move_gesture(long long ns,float x,float y,int *need_redraw){
  if(!touch_have_start){ touch_begin_gesture(ns,x,y); return; }
  float dx=x-touch_last_x, dy=y-touch_last_y;
  touch_total_x=x-touch_start_x;
  touch_total_y=y-touch_start_y;
  touch_current_lx=x;
  touch_current_ly=y;
  const float threshold=10.0f;
  if(!touch_dragging){
    if(fabsf(touch_total_x)>=threshold||fabsf(touch_total_y)>=threshold){
      touch_cancel_tap=1;
      if(touch_scroll_eligible&&fabsf(touch_total_y)>=threshold&&fabsf(touch_total_y)>=fabsf(touch_total_x)*1.15f){
        touch_dragging=1;
        /* Apply the full displacement, including the threshold-crossing part. */
        scroll_by(-touch_total_y);
        long long elapsed=ns-touch_down_ns;
        if(elapsed>0){
          float v=-touch_total_y/((float)elapsed/1000000.0f);
          scroll_vel=touch_clampf(v,-4.0f,4.0f);
        }
        touch_last_motion_ns=ns;
        *need_redraw=1;
        touch_note_ui_change(ns);
      }
    }
  }else if(dx!=0.0f||dy!=0.0f){
    scroll_by(-dy);
    long long elapsed=ns-touch_last_motion_ns;
    if(elapsed>0&&elapsed<=120000000LL){
      float instant=-dy/((float)elapsed/1000000.0f);
      instant=touch_clampf(instant,-4.0f,4.0f);
      float alpha=1.0f-expf(-((float)elapsed/1000000000.0f)/0.055f);
      scroll_vel+=alpha*(instant-scroll_vel);
    }else if(elapsed>120000000LL){
      scroll_vel=0.0f;
    }
    touch_last_motion_ns=ns;
    *need_redraw=1;
    touch_note_ui_change(ns);
  }
  touch_last_x=x;
  touch_last_y=y;
}

static void touch_finish_gesture(long long ns,int *need_redraw){
  if(touch_contact){ return; }
  long long dur=ns-touch_down_ns;
  if(dur<0) dur=0;
  if(touch_dragging){
    if(ns-touch_last_motion_ns>100000000LL) scroll_vel=0.0f;
  }else{
    scroll_vel=0.0f;
    if(touch_have_start&&!touch_cancel_tap&&dur<450000000LL){
      if(handle_tap(touch_start_x,touch_start_y)){ *need_redraw=1; touch_note_ui_change(ns); }
    }
  }
  touch_have_start=0;
  touch_scroll_eligible=0;
  touch_dragging=0;
  touch_cancel_tap=0;
  touch_total_x=touch_total_y=0.0f;
  g_touch_down=0;
}

static void touch_commit_report(long long ns,int *need_redraw){
  int was_contact=touch_contact;
  int want_contact=touch_pending_contact_valid?touch_pending_contact:touch_contact;
  touch_pending_contact_valid=0;
  touch_sample_ns=ns;

  if(!was_contact&&want_contact){
    touch_contact=1;
    g_touch_down=1;
    touch_down_ns=ns;
    touch_last_motion_ns=ns;
    touch_have_start=0;
    touch_dragging=0;
    touch_cancel_tap=0;
    touch_total_x=touch_total_y=0.0f;
    scroll_vel=0.0f;
  }

  float x=0.0f,y=0.0f;
  int have_point=touch_map_point(&x,&y);
  if(touch_contact&&have_point){
    if(!touch_have_start){
      touch_begin_gesture(ns,x,y);
    }else if(touch_report_pos_changed){
      touch_move_gesture(ns,x,y,need_redraw);
    }else if(ns-touch_last_motion_ns>90000000LL){
      scroll_vel=0.0f;
      touch_last_motion_ns=ns;
    }
  }

  touch_report_pos_changed=0;
  if(was_contact&&!want_contact){
    touch_contact=0;
    g_touch_down=0;
    touch_finish_gesture(ns,need_redraw);
  }else{
    touch_contact=want_contact;
    g_touch_down=touch_contact;
  }
}

static void touch_process_event(const struct input_event *ev,int *need_redraw){
  if(ev->type==EV_ABS){
    if(ev->code==ABS_MT_SLOT){
      touch_current_slot=ev->value;
    }else if(touch_has_slot&&touch_current_slot!=0){
      /* Deliberately track only slot 0; never fold another finger into this drag. */
    }else if(touch_use_mt&&ev->code==ABS_MT_POSITION_X){
      touch_raw_x=ev->value; touch_have_x=1; touch_report_pos_changed=1;
    }else if(touch_use_mt&&ev->code==ABS_MT_POSITION_Y){
      touch_raw_y=ev->value; touch_have_y=1; touch_report_pos_changed=1;
    }else if(!touch_use_mt&&ev->code==touch_abs_x_code){
      touch_raw_x=ev->value; touch_have_x=1; touch_report_pos_changed=1;
    }else if(!touch_use_mt&&ev->code==touch_abs_y_code){
      touch_raw_y=ev->value; touch_have_y=1; touch_report_pos_changed=1;
    }else if(touch_use_mt&&touch_has_tracking&&ev->code==ABS_MT_TRACKING_ID){
      touch_pending_contact=ev->value>=0;
      touch_pending_contact_valid=1;
    }
  }else if(ev->type==EV_KEY&&touch_has_key&&(ev->code==BTN_TOUCH||ev->code==BTN_MOUSE)){
    if(ev->value==0||ev->value==1){
      touch_pending_contact=ev->value==1;
      touch_pending_contact_valid=1;
    }
  }else if(ev->type==EV_SYN&&ev->code==SYN_REPORT){
    touch_commit_report(touch_event_ns(ev),need_redraw);
  }
}

/* Configure an already-open evdev fd. Kept separate to make ioctl checks testable. */
static int touch_init_fd(int fd){
  int clock_id=CLOCK_MONOTONIC;
  if(MI_INPUT_IOCTL(fd,EVIOCSCLOCKID,&clock_id)<0) return -1;
  unsigned long evbits[MI_INPUT_WORDS(EV_MAX+1)];
  unsigned long absbits[MI_INPUT_WORDS(ABS_MAX+1)];
  unsigned long keybits[MI_INPUT_WORDS(KEY_MAX+1)];
  for(size_t i=0;i<sizeof evbits/sizeof evbits[0];i++) evbits[i]=0;
  for(size_t i=0;i<sizeof absbits/sizeof absbits[0];i++) absbits[i]=0;
  for(size_t i=0;i<sizeof keybits/sizeof keybits[0];i++) keybits[i]=0;
  if(MI_INPUT_IOCTL(fd,EVIOCGBIT(0,sizeof evbits),evbits)<0) return -1;
  if(!MI_INPUT_BIT(evbits,EV_ABS)||!MI_INPUT_BIT(evbits,EV_SYN)) return -1;
  if(MI_INPUT_IOCTL(fd,EVIOCGBIT(EV_ABS,sizeof absbits),absbits)<0) return -1;
  if(MI_INPUT_BIT(evbits,EV_KEY)){
    if(MI_INPUT_IOCTL(fd,EVIOCGBIT(EV_KEY,sizeof keybits),keybits)<0) return -1;
  }
  int mt_pair=MI_INPUT_BIT(absbits,ABS_MT_POSITION_X)&&MI_INPUT_BIT(absbits,ABS_MT_POSITION_Y);
  int abs_pair=MI_INPUT_BIT(absbits,ABS_X)&&MI_INPUT_BIT(absbits,ABS_Y);
  int has_key=MI_INPUT_BIT(keybits,BTN_TOUCH)||MI_INPUT_BIT(keybits,BTN_MOUSE);
  int has_tracking=mt_pair&&MI_INPUT_BIT(absbits,ABS_MT_TRACKING_ID);
  if(!mt_pair&&!abs_pair) return -1;
  if(!has_key&&!has_tracking) return -1;

  int xcode=mt_pair?ABS_MT_POSITION_X:ABS_X;
  int ycode=mt_pair?ABS_MT_POSITION_Y:ABS_Y;
  struct input_absinfo xi,yi;
  if(MI_INPUT_IOCTL(fd,EVIOCGABS(xcode),&xi)<0||MI_INPUT_IOCTL(fd,EVIOCGABS(ycode),&yi)<0) return -1;
  if(xi.maximum<=xi.minimum||yi.maximum<=yi.minimum) return -1;
  char devname[128]={0};
  if(MI_INPUT_IOCTL(fd,EVIOCGNAME(sizeof devname),devname)<0) return -1;
  if(strstr(devname,"FTSC1000")==NULL) return -1;

  touch_use_mt=mt_pair;
  touch_has_slot=mt_pair&&MI_INPUT_BIT(absbits,ABS_MT_SLOT);
  touch_has_tracking=has_tracking;
  touch_has_key=has_key;
  touch_abs_x_code=xcode; touch_abs_y_code=ycode;
  touch_x_min=xi.minimum; touch_x_max=xi.maximum;
  touch_y_min=yi.minimum; touch_y_max=yi.maximum;
  touch_state_reset();
  touch_raw_x=xi.value; touch_raw_y=yi.value;
  touch_have_x=touch_have_y=1;
  return 0;
}

/* Opens the configured FTSC1000 evdev node, verifies capabilities/ranges, and
 * requests event timestamps in CLOCK_MONOTONIC so they match nowms/submit timing. */
static int touch_init(void){
#ifndef TOUCH_DEV
  errno=EINVAL;
  return -1;
#else
  if(!TOUCH_DEV[0]){ errno=ENODEV; return -1; }
  int fd=MI_INPUT_OPEN(TOUCH_DEV,O_RDONLY|O_NONBLOCK|O_CLOEXEC);
  if(fd<0) return -1;
  if(touch_init_fd(fd)<0){ MI_INPUT_CLOSE(fd); return -1; }
  tfd=fd;
  return 0;
#endif
}

static void poll_touch(int *need_redraw){
  touch_ui_sample_ns=0;
  if(tfd<0||!need_redraw) return;
#ifdef MIPAD_INPUT_TEST
  (void)need_redraw;
#else
  struct input_event ev[64];
  for(;;){
    ssize_t n=read(tfd,ev,sizeof ev);
    if(n<0){ if(errno==EINTR) continue; if(errno==EAGAIN||errno==EWOULDBLOCK) break; return; }
    if(n==0) break;
    if(n%(ssize_t)sizeof(struct input_event)!=0) return;
    size_t count=(size_t)n/sizeof(struct input_event);
    for(size_t i=0;i<count;i++) touch_process_event(&ev[i],need_redraw);
    if(count<sizeof ev/sizeof ev[0]) break;
  }
#endif
}

#ifdef MIPAD_INPUT_TEST
static void touch_test_reset(void){
  touch_x_min=0; touch_x_max=PW-1;
  touch_y_min=0; touch_y_max=PH-1;
  touch_abs_x_code=ABS_X; touch_abs_y_code=ABS_Y;
  touch_use_mt=0; touch_has_slot=0; touch_has_tracking=0; touch_has_key=1;
  page=5; bv_cnt=40; song_cnt=20; bv_spx=0; bv_scroll=0; mu_off=0;
  touch_state_reset();
}
static void touch_test_feed(const struct input_event *events,size_t n,int *need_redraw){
  for(size_t i=0;i<n;i++) touch_process_event(&events[i],need_redraw);
}
#endif

#endif /* MIPAD_INPUT_H */
