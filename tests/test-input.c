#define _GNU_SOURCE
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/time.h>
#include <time.h>
#include <stdint.h>
/* Minimal Linux evdev ABI shim for host-side synthetic tests. */
struct input_event { struct timeval time; uint16_t type,code; int32_t value; };
struct input_absinfo { int32_t value,minimum,maximum,fuzz,flat,resolution; };
#define EV_SYN 0
#define EV_KEY 1
#define EV_ABS 3
#define EV_MAX 0x1f
#define SYN_REPORT 0
#define BTN_MOUSE 0x110
#define BTN_TOUCH 0x14a
#define ABS_X 0
#define ABS_Y 1
#define ABS_MT_SLOT 0x2f
#define ABS_MT_POSITION_X 0x35
#define ABS_MT_POSITION_Y 0x36
#define ABS_MT_TRACKING_ID 0x39
#define ABS_MAX 0x3f
#define KEY_MAX 0x2ff
#define EVIOCSCLOCKID 0x4000UL
#define EVIOCGBIT(ev,len) (0x1000UL+(unsigned long)(ev))
#define EVIOCGABS(abs) (0x2000UL+(unsigned long)(abs))
#define EVIOCGNAME(len) (0x3000UL+(unsigned long)(len))

#define PW 1536
#define PH 2048
#define LW 2048
#define LH 1536
#define TOUCH_DEV "/dev/input/event-ftsc1000"

static int page=5;
static int tfd=-1;
static int bv_cnt=40,bv_scroll=0,song_cnt=20;
static float bv_spx=0.0f,mu_off=0.0f,scroll_vel=0.0f;
static int g_touch_down=0;
static float g_cos=0.0f,g_sin=1.0f,g_scale=1.0f;
static int taps=0;
static float tapped_x=0,tapped_y=0;
static char mock_name[128]="FTSC1000:00 2808:509C";
static int close_count=0,got_monotonic=0;

static int handle_tap(float x,float y){ taps++; tapped_x=x; tapped_y=y; return 1; }
static int mock_open(const char *path,int flags){ (void)flags; return strcmp(path,TOUCH_DEV)==0?42:-1; }
static int mock_close(int fd){ assert(fd==42); close_count++; return 0; }

static void bit_set(unsigned long *bits,int code){
  bits[(unsigned)code/(sizeof(unsigned long)*8)]|=1UL<<((unsigned)code%(sizeof(unsigned long)*8));
}
static int mock_ioctl(int fd,unsigned long req,void *arg){
  assert(fd==42);
  if(req==EVIOCSCLOCKID){ got_monotonic=(*(int*)arg==CLOCK_MONOTONIC); return got_monotonic?0:-1; }
  if(req==EVIOCGBIT(0,((EV_MAX+1+sizeof(unsigned long)*8-1)/(sizeof(unsigned long)*8))*sizeof(unsigned long))){
    unsigned long *bits=(unsigned long*)arg; bit_set(bits,EV_KEY); bit_set(bits,EV_ABS); bit_set(bits,EV_SYN); return 0;
  }
  if(req==EVIOCGBIT(EV_ABS,sizeof(unsigned long)*((ABS_MAX+1+sizeof(unsigned long)*8)/(sizeof(unsigned long)*8)))){
    unsigned long *bits=(unsigned long*)arg;
    bit_set(bits,ABS_MT_POSITION_X); bit_set(bits,ABS_MT_POSITION_Y);
    bit_set(bits,ABS_MT_SLOT); bit_set(bits,ABS_MT_TRACKING_ID);
    bit_set(bits,ABS_X); bit_set(bits,ABS_Y); return 0;
  }
  if(req==EVIOCGBIT(EV_KEY,sizeof(unsigned long)*((KEY_MAX+1+sizeof(unsigned long)*8)/(sizeof(unsigned long)*8)))){
    unsigned long *bits=(unsigned long*)arg; bit_set(bits,BTN_TOUCH); return 0;
  }
  if(req==EVIOCGABS(ABS_MT_POSITION_X)){
    struct input_absinfo *i=arg; memset(i,0,sizeof *i); i->minimum=0;i->maximum=1536;i->value=5; return 0;
  }
  if(req==EVIOCGABS(ABS_MT_POSITION_Y)){
    struct input_absinfo *i=arg; memset(i,0,sizeof *i); i->minimum=0;i->maximum=2048;i->value=43; return 0;
  }
  if(req==EVIOCGNAME(128)){ snprintf((char*)arg,128,"%s",mock_name); return (int)strlen(mock_name); }
  fprintf(stderr,"unexpected ioctl request %#lx\n",req);
  return -1;
}
#define MIPAD_INPUT_TEST
#define MI_INPUT_IOCTL(fd,req,arg) mock_ioctl((fd),(req),(void*)(arg))
#define MI_INPUT_OPEN(path,flags) mock_open((path),(flags))
#define MI_INPUT_CLOSE(fd) mock_close(fd)
#include "../src/mipad-input.h"

static struct input_event event_at(int type,int code,int value,long long ns){
  struct input_event e; memset(&e,0,sizeof e); e.type=(unsigned short)type; e.code=(unsigned short)code; e.value=value;
  e.time.tv_sec=(time_t)(ns/1000000000LL); e.time.tv_usec=(suseconds_t)((ns%1000000000LL)/1000LL); return e;
}
static void feed(const struct input_event *e,size_t n,int *redraw){ touch_test_feed(e,n,redraw); }
static void append(struct input_event *e,size_t *n,int type,int code,int value,long long ns){ e[(*n)++]=event_at(type,code,value,ns); }
static void report(struct input_event *e,size_t *n,long long ns){ append(e,n,EV_SYN,SYN_REPORT,0,ns); }
static void raw_xy(int *rawx,int *rawy,float lx,float ly){
  /* inverse of g_ang=+90deg transform in touch_map_point */
  *rawx=(int)lrintf((1536.0f-ly)*(1536.0f/1535.0f));
  *rawy=(int)lrintf(lx*(2048.0f/2047.0f));
}
static void touch_contact_report(struct input_event *e,size_t *n,int down,float lx,float ly,long long ns,int change_x,int change_y){
  int x,y; raw_xy(&x,&y,lx,ly);
  if(down>=0) append(e,n,EV_KEY,BTN_TOUCH,down,ns);
  if(change_x) append(e,n,EV_ABS,ABS_MT_POSITION_X,x,ns);
  if(change_y) append(e,n,EV_ABS,ABS_MT_POSITION_Y,y,ns);
  report(e,n,ns);
}
static void reset_test(void){
  taps=0; tapped_x=tapped_y=0; got_monotonic=0; close_count=0;
  touch_test_reset();
  touch_use_mt=1;touch_has_slot=1;touch_has_tracking=1;touch_has_key=1;
  touch_abs_x_code=ABS_MT_POSITION_X;touch_abs_y_code=ABS_MT_POSITION_Y;
  touch_x_min=0;touch_x_max=1536;touch_y_min=0;touch_y_max=2048;
  touch_have_x=touch_have_y=0;
  tfd=-1;g_cos=0;g_sin=1;g_scale=1;
}

static void test_touch_init_validation(void){
  reset_test(); assert(touch_init()==0); assert(tfd==42); assert(got_monotonic);
  assert(touch_x_min==0&&touch_x_max==1536&&touch_y_min==0&&touch_y_max==2048);
  assert(touch_raw_x==5&&touch_raw_y==43&&touch_have_x&&touch_have_y);
  reset_test(); snprintf(mock_name,sizeof mock_name,"not a touchscreen");
  assert(touch_init()<0); assert(tfd==-1); assert(close_count==1);
  snprintf(mock_name,sizeof mock_name,"FTSC1000:00 2808:509C");
}

static void test_missing_axis_and_monotonic_timestamp(void){
  reset_test(); int redraw=0; struct input_event e[16];size_t n=0;
  long long t=1000000000LL;
  touch_contact_report(e,&n,1,160,250,t,1,1); feed(e,n,&redraw); n=0;
  float start=bv_spx; assert(touch_sample_ns==t);
  t+=20000000LL;
  /* Only X changes; Y must retain its last valid sample instead of becoming 0. */
  touch_contact_report(e,&n,-1,160,190,t,1,0); feed(e,n,&redraw); n=0;
  assert(bv_spx>start+45.0f&&bv_spx<start+75.0f);
  assert(touch_sample_ns==t);
  t+=20000000LL; touch_contact_report(e,&n,0,160,190,t,0,0); feed(e,n,&redraw);
  assert(touch_sample_ns==t); assert(touch_sample_ns>1000000000LL);
  assert(taps==0);
}

static void test_batched_swipe_direction_and_no_duplicate_tap(void){
  reset_test(); int redraw=0; struct input_event e[32]; size_t n=0;
  long long t=2000000000LL;
  touch_contact_report(e,&n,1,160,420,t,1,1);
  t+=16000000LL; touch_contact_report(e,&n,-1,160,320,t,1,1);
  t+=16000000LL; touch_contact_report(e,&n,-1,160,220,t,1,1);
  t+=16000000LL; touch_contact_report(e,&n,0,160,220,t,0,0);
  feed(e,n,&redraw); /* all reports delivered in one read batch */
  assert(redraw); assert(bv_spx>180.0f); assert(bv_spx<220.0f);
  assert(bv_scroll==2); assert(taps==0); assert(scroll_vel>0.0f);

  reset_test(); redraw=0; n=0; t=3000000000LL;
  touch_contact_report(e,&n,1,160,260,t,1,1);
  t+=25000000LL; touch_contact_report(e,&n,0,160,260,t,0,0);
  feed(e,n,&redraw); assert(taps==1); assert(fabsf(tapped_x-160)<2.0f); assert(fabsf(tapped_y-260)<2.0f);
  /* A second tap is one separate action; release+coords in same report still fires only once. */
  n=0;t+=200000000LL;
  touch_contact_report(e,&n,1,300,300,t,1,1);
  t+=25000000LL; touch_contact_report(e,&n,0,300,300,t,0,0);
  feed(e,n,&redraw); assert(taps==2);
}

static void test_reverse_swipe_and_music_row_offset(void){
  reset_test(); int redraw=0; struct input_event e[32];size_t n=0;
  long long t=4000000000LL;
  touch_contact_report(e,&n,1,160,220,t,1,1);
  t+=20000000LL;touch_contact_report(e,&n,-1,160,320,t,1,1);
  t+=20000000LL;touch_contact_report(e,&n,0,160,320,t,0,0);
  feed(e,n,&redraw); assert(bv_spx==0.0f); assert(scroll_vel<=0.0f);

  reset_test();page=4;redraw=0;n=0;t=5000000000LL;
  touch_contact_report(e,&n,1,100,1200,t,1,1);
  t+=20000000LL;touch_contact_report(e,&n,-1,100,1100,t,1,1);
  t+=20000000LL;touch_contact_report(e,&n,0,100,1100,t,0,0);
  feed(e,n,&redraw); assert(mu_off>1.0f&&mu_off<2.0f); assert(scroll_vel>0.0f);
  scroll_by(74.0f); assert(mu_off>2.0f&&mu_off<3.0f);
}

static float run_inertia(int steps){
  reset_test();page=5;bv_spx=100.0f;scroll_vel=0.5f;
  float dt=0.2f/(float)steps;
  for(int i=0;i<steps;i++) scroll_tick(dt);
  return bv_spx;
}
static void test_inertia_time_step_independence_and_idle_release(void){
  float a=run_inertia(1),b=run_inertia(2),c=run_inertia(20);
  assert(fabsf(a-b)<0.02f); assert(fabsf(a-c)<0.03f);
  reset_test();int redraw=0;struct input_event e[24];size_t n=0;
  long long t=6000000000LL;
  touch_contact_report(e,&n,1,160,400,t,1,1); feed(e,n,&redraw); n=0;
  t+=20000000LL;touch_contact_report(e,&n,-1,160,300,t,1,1);feed(e,n,&redraw);n=0;
  t+=200000000LL;touch_contact_report(e,&n,0,160,300,t,0,0);feed(e,n,&redraw);
  assert(scroll_vel==0.0f);
}

int main(void){
  (void)poll_touch; /* compile-check production entry point in test translation unit */
  test_touch_init_validation();
  test_missing_axis_and_monotonic_timestamp();
  test_batched_swipe_direction_and_no_duplicate_tap();
  test_reverse_swipe_and_music_row_offset();
  test_inertia_time_step_independence_and_idle_release();
  puts("input tests passed");
  return 0;
}
