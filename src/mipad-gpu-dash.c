// mipad-gpu-dash — GPU 版仪表盘（DRM + EGL + GLES2）
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <math.h>
#include <time.h>
#include <sys/ioctl.h>
#include <sys/statvfs.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
extern char **environ;
#include <netinet/in.h>
#include <arpa/inet.h>
#include <poll.h>
#include <pthread.h>
#include <linux/input.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#include <gbm.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include "mipad-config.h"

static mipad_config_t mp_cfg;
static int mp_state_fd=-1, mp_runtime_fd=-1;
/* Only fixed internal basenames are passed to these helpers. The parent
 * directories are validated as private before any application file is opened. */
static const char* mp_state_file(const char*name){
  static _Thread_local char path[MIPAD_CONFIG_PATH_MAX+64];
  snprintf(path,sizeof path,"%s/%s",mp_cfg.state_dir,name);
  return path;
}
static const char* mp_runtime_file(const char*name){
  static _Thread_local char path[MIPAD_CONFIG_PATH_MAX+64];
  snprintf(path,sizeof path,"%s/%s",mp_cfg.runtime_dir,name);
  return path;
}
#define MIPAD_PERF_REPORT_PATH mp_runtime_file("perf.txt")
#include "mipad-perf.h"

#define PW 1536
#define PH 2048
#define LW 2048
#define LH 1536
#define COLS (LW/16)
#define ROWS (LH/32)
#define FONT mp_cfg.font
#define FONTSZ 28
#define ATLAS 2048

#define ACCEL_DIR "/sys/bus/iio/devices/iio:device1/"
#define TOUCH_DEV mp_cfg.touch_device
#define BL_FILE "/sys/class/backlight/lcd-backlight/brightness"
#define TRAFFIC_FILE mp_state_file("remote-traffic")

/* ---------- 数据 ---------- */
static double cpu_pct[8]; static int ncpu=4;
static double loadv[3],mem_u,mem_t,swp_u,swp_t,dk_u,dk_t,rxr,txr;
static int t_soc=-1,t_pnit=-1,t_bat=-1,bat=-1,bl=-1,vol=-1;
static char batst[24]="?";
static double up_s;
static long long nowms(void);
static long long perf_ns(void);

/* ---------- 库仑计：硬件电量计已损坏，自己积分电流算真实电量 ---------- */
#define SOC_FILE mp_state_file("soc")
#define SOC_FULL_MAH 3200.0        /* 可用容量估计（老化后约 50%）*/
static double soc_mah=-1.0;        /* 剩余 mAh，-1 = 未初始化 */
static long long soc_last_ms=0;
static int soc_pct=0;
static double soc_cap_mah=SOC_FULL_MAH;
static double soc_disch=0.0;      /* 自上次满电以来累计放出的 mAh，用于自动标定容量 */

static void soc_load(void){
  FILE*fp=fopen(SOC_FILE,"r");
  if(!fp) return;
  int n=fscanf(fp,"%lf %lf %lf",&soc_mah,&soc_cap_mah,&soc_disch);
  if(n<2){ soc_mah=-1.0; soc_cap_mah=SOC_FULL_MAH; soc_disch=0; }
  else if(n<3) soc_disch=(soc_cap_mah>soc_mah)?(soc_cap_mah-soc_mah):0;
  fclose(fp);
}
static void soc_log(double volt,long ua){
  FILE*fp=fopen(mp_runtime_file("soc.log"),"a");
  if(!fp) return;
  fprintf(fp,"%lld %.1f %.3f %ld\n",(long long)time(NULL),soc_mah,volt,ua);
  fclose(fp);
}
static void soc_save(void){
  FILE*fp=fopen(SOC_FILE,"w");
  if(!fp) return;
  fprintf(fp,"%.2f %.2f %.2f\n",soc_mah,soc_cap_mah,soc_disch);
  fclose(fp);
}
/* 每 200ms 调用一次：积分电流 */
static void soc_update(long ua, double volt){
  long long now=nowms();
  if(soc_mah<0.0){
    /* 首次运行：用硬件电量计的百分比做种子 */
    soc_mah = (bat>0? (double)bat/100.0 : 0.5) * soc_cap_mah;
  }
  if(soc_last_ms>0){
    double dt=(double)(now-soc_last_ms)/1000.0;
    if(dt>0.0 && dt<10.0){
      double dmah=(double)ua*dt/3600000.0;  /* µA·s → mAh */
      soc_mah += dmah;
      if(dmah<0) soc_disch += -dmah;        /* 累计放出量 */
    }
  }
  soc_last_ms=now;

  /* 锚点1：充电末端（电压高且电流很小）→ 视为 100% */
  if(ua>0 && ua<120000 && volt>4.15){
    soc_mah=soc_cap_mah;
    soc_disch=0.0;                          /* 满电，重新开始计放出量 */
  }
  /* 锚点2：电压极低 → 视为 0% */
  if(volt<3.40 && volt>2.0){
    /* 放到底：这段时间累计放出的电量就是真实容量 */
    if(soc_disch>400.0 && soc_disch<9000.0){
      soc_cap_mah=soc_disch;
      if(soc_cap_mah<500.0) soc_cap_mah=500.0;
    }
    soc_mah=0.0;
  }

  if(soc_mah<0.0) soc_mah=0.0;
  if(soc_mah>soc_cap_mah) soc_mah=soc_cap_mah;
  int p=(int)(soc_mah/soc_cap_mah*100.0+0.5);
  if(p<0)p=0; if(p>100)p=100;
  soc_pct=p;
}

#define BHIST 240
static double bat_hist[BHIST]; static int bat_n=0;
static int bat_state[BHIST];          /* 0=放电 1=充电 2=已满 */
static double bat_volt=0, bat_pwr=0;
static int chg_online=0;
/* Charging writes are not part of the public release, even with hardware opt-in. */
static int auto_bright=0;
static int als_raw=0;
static char bat_eta[32]="";
static int bat_mode=0;   /* 0=放电 1=充电 2=接电待机 */
static int volt_pct=0;   /* 按电压估算的电量百分比 */
#define CFG_FILE mp_state_file("controls")
static void cfg_save(void){
  if(!mp_cfg.enable_hardware_control) return;
  FILE*fp=fopen(CFG_FILE,"w");
  if(!fp) return;
  fprintf(fp,"%d\n",auto_bright);
  fclose(fp);
}
static void cfg_load(void){
  if(!mp_cfg.enable_hardware_control) return;
  FILE*fp=fopen(CFG_FILE,"r");
  if(!fp) return;
  int a=0;
  if(fscanf(fp,"%d",&a)==1 && (a==0||a==1)) auto_bright=a;
  fclose(fp);
}

/* 锂电单节放电曲线（电压 -> 百分比），用于交叉验证电量计 */
static int volt_to_pct(double v){
  static const double vol[12]={4.20,4.10,4.00,3.93,3.87,3.82,3.79,3.77,3.74,3.70,3.60,3.40};
  static const int    pct[12]={ 100,  90,  80,  70,  60,  50,  40,  30,  20,  10,   5,   0};
  if(v>=vol[0]) return 100;
  for(int i=0;i<11;i++){
    if(v>=vol[i+1]){
      double f=(v-vol[i+1])/(vol[i]-vol[i+1]);
      int r=(int)(pct[i+1]+f*(pct[i]-pct[i+1])+0.5);
      if(r>100)r=100; if(r<0)r=0;
      return r;
    }
  }
  return 0;
}
static double cum_rx_t=0, cum_tx_t=0;
static unsigned long long prx_t=0, ptx_t=0;
#define SELF_TRAFFIC mp_state_file("traffic")
static unsigned long long pidle[8],ptot[8],prx,ptx;
static int svc_on[6];
static const char*svcs[]={"ssh","systemd-logind","systemd-udevd","mipad-gpu","systemd-journald","networking"};
static const char*svc_cn[]={"SSH 服务","登录管理","设备管理","仪表盘","系统日志","网络"};

typedef struct{const char*name;const char*alias;const char*ip;struct in_addr addr;int rtt,up,fail,score;
  double load;int mempct,have_stat;double cum_rx,cum_tx;double d1t,d1u,d2t,d2u;int ntemp;
  unsigned long long prx,ptx;double nrx,ntx;long long last_ms;}srv_t;
#define NAS_N 4
/* No remote target, key alias, or network probe is shipped in this release. */
static srv_t srvs[NAS_N]={
  {.name="Disabled",.alias="",.ip="",.rtt=-1,.mempct=-1,.ntemp=-1},
  {.name="Disabled",.alias="",.ip="",.rtt=-1,.mempct=-1,.ntemp=-1},
  {.name="Disabled",.alias="",.ip="",.rtt=-1,.mempct=-1,.ntemp=-1},
  {.name="Disabled",.alias="",.ip="",.rtt=-1,.mempct=-1,.ntemp=-1},
};
static pthread_mutex_t srv_lk=PTHREAD_MUTEX_INITIALIZER;

static int rl(const char*p,long*o){char b[64];FILE*f=fopen(p,"r");if(!f)return -1;
 if(!fgets(b,sizeof b,f)){fclose(f);return -1;}fclose(f);*o=strtol(b,NULL,10);return 0;}
static int rs(const char*p,char*o,size_t n){FILE*f=fopen(p,"r");if(!f)return -1;
 if(!fgets(o,n,f)){fclose(f);return -1;}fclose(f);o[strcspn(o,"\n")]=0;return 0;}
static long long nowms(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);
  return (long long)t.tv_sec*1000+t.tv_nsec/1000000;}

static void read_cpu(void){
  FILE*f=fopen("/proc/stat","r");if(!f)return;
  char l[256];int n=0;
  while(fgets(l,sizeof l,f)){
    if(strncmp(l,"cpu",3))break;
    if(l[3]==' ')continue;
    unsigned long long u,ni,sy,id,io,ir,so,st;
    if(sscanf(l,"cpu%*d %llu %llu %llu %llu %llu %llu %llu %llu",&u,&ni,&sy,&id,&io,&ir,&so,&st)<4)continue;
    unsigned long long t=u+ni+sy+id+io+ir+so+st; double v=0;
    if(ptot[n]){unsigned long long dt=t-ptot[n],di=id-pidle[n]; v=dt?(100.0*(double)(dt-di)/(double)dt):0;}
    cpu_pct[n]=v; ptot[n]=t; pidle[n]=id; if(++n>=8)break;
  }
  ncpu=n?n:4; fclose(f);
  FILE*x=fopen("/proc/loadavg","r");
  if(x){if(fscanf(x,"%lf %lf %lf",&loadv[0],&loadv[1],&loadv[2])!=3){}fclose(x);}
}
static void read_mem(void){
  FILE*f=fopen("/proc/meminfo","r");if(!f)return;
  char k[64];long v;double mt=0,ma=0,st=0,sf=0;
  while(fscanf(f,"%63s %ld kB\n",k,&v)==2){
    if(!strcmp(k,"MemTotal:"))mt=v; else if(!strcmp(k,"MemAvailable:"))ma=v;
    else if(!strcmp(k,"SwapTotal:"))st=v; else if(!strcmp(k,"SwapFree:"))sf=v;
  }
  fclose(f); mem_t=mt/1024;mem_u=(mt-ma)/1024;swp_t=st/1024;swp_u=(st-sf)/1024;
}
static void read_net(void){
  FILE*f=fopen("/proc/net/dev","r");if(!f)return;
  char l[512];unsigned long long rx=0,tx=0;int sk=2;
  while(fgets(l,sizeof l,f)){
    if(sk-->0)continue;
    char*c=strchr(l,':');if(!c)continue;*c=' ';
    unsigned long long r=0,t=0;
    if(sscanf(c+1,"%llu %*u %*u %*u %*u %*u %*u %*u %llu",&r,&t)==2){rx+=r;tx+=t;}
  }
  fclose(f);
  rxr=prx?(double)(rx-prx)/1048576.0:0; txr=ptx?(double)(tx-ptx)/1048576.0:0;
  if(prx_t){
    if(rx>=prx_t) cum_rx_t+=(double)(rx-prx_t);
    if(tx>=ptx_t) cum_tx_t+=(double)(tx-ptx_t);
  }
  prx_t=rx; ptx_t=tx;
  prx=rx;ptx=tx;
}
static void read_disk(void){
  struct statvfs v;
  if(statvfs("/",&v)==0){dk_t=(double)v.f_blocks*v.f_frsize/1073741824.0;
    dk_u=dk_t-(double)v.f_bavail*v.f_frsize/1073741824.0;}
}
static int rtemp(const char*z){
  char p[128],b[64];snprintf(p,sizeof p,"/sys/class/thermal/%s/temp",z);
  FILE*f=fopen(p,"r");if(!f)return -1;
  if(!fgets(b,sizeof b,f)){fclose(f);return -1;}fclose(f);return atoi(b)/1000;
}
static void read_temps(void){
  long v;
  if(rl("/sys/class/power_supply/bq27520-0/capacity",&v)==0)bat=v;
  rs("/sys/class/power_supply/bq27520-0/status",batst,sizeof batst);
  if(rl(BL_FILE,&v)==0)bl=v;
  {
    long uv=0, ua=0, on=0;
    if(rl("/sys/class/power_supply/bq27520-0/voltage_now",&uv)==0) bat_volt=(double)uv/1000000.0;
    if(rl("/sys/class/power_supply/bq27520-0/current_now",&ua)==0){
      bat_pwr=bat_volt*(double)ua/1000000.0;
      /* 电量计未校准（charge_now > charge_full），不信 status，改用电流方向判断 */
      if(ua < -20000)      bat_mode=0;   /* 在放电 */
      else if(ua >  20000) bat_mode=1;   /* 在充电 */
      else                 bat_mode=2;   /* 电流接近 0：待机 */
    }
    if(rl("/sys/class/power_supply/bq25890-charger-0/online",&on)==0){
      chg_online=(int)on;
      if(!chg_online) bat_mode=0;        /* 没插电源必然在放电 */
    }
    soc_update(ua, bat_volt);            /* 库仑计积分 */
  }
  {
    long ua=0, cf=0;
    rl("/sys/class/power_supply/bq27520-0/current_now",&ua);
    rl("/sys/class/power_supply/bq27520-0/charge_full",&cf);
    volt_pct=volt_to_pct(bat_volt);
    bat_eta[0]=0;
    if(cf>0 && bat>=0){
      double ua_abs=fabs((double)ua);
      if(ua_abs>20000){
        double hrs;
        if(ua<0) hrs=((double)bat/100.0*(double)cf)/ua_abs;        /* 放电：当前电量/放电电流 */
        else     hrs=((100.0-(double)bat)/100.0*(double)cf)/ua_abs; /* 充电：待充电量/充电电流 */
        if(hrs>0.05 && hrs<99.0){
          int hh=(int)hrs, mm=(int)((hrs-hh)*60.0);
          snprintf(bat_eta,sizeof bat_eta,"%s %dh%02dm",
                   (ua<0)?"剩余":"距满",hh,mm);
        }
      }
    }
  }
  t_soc=rtemp("thermal_zone6");t_pnit=rtemp("thermal_zone5");t_bat=rtemp("thermal_zone8");
  FILE*u=fopen("/proc/uptime","r");if(u){double d=0;if(fscanf(u,"%lf",&d)==1)up_s=d;fclose(u);}
}
static void read_vol(void){
  vol=-1;
  FILE*p=popen("timeout 3 amixer -c 0 cget name=SoftMaster 2>/dev/null | sed -n 's/^  : values=//p'","r");
  if(p){char l[64];if(fgets(l,sizeof l,p))vol=atoi(l)*100/255;pclose(p);}
}
static void read_svc(void){
  for(int i=0;i<6;i++){
    char c[200];snprintf(c,sizeof c,"timeout 3 systemctl is-active %s 2>/dev/null",svcs[i]);
    FILE*p=popen(c,"r");svc_on[i]=0;
    if(p){char b[32];if(fgets(b,sizeof b,p))svc_on[i]=!strncmp(b,"active",6);pclose(p);}
  }
}
static void self_load(void){
  FILE*fp=fopen(SELF_TRAFFIC,"r");
  if(!fp) return;
  if(fscanf(fp,"%lf %lf",&cum_rx_t,&cum_tx_t)!=2){ cum_rx_t=0; cum_tx_t=0; }
  fclose(fp);
}
static void self_save(void){
  FILE*fp=fopen(SELF_TRAFFIC,"w");
  if(!fp) return;
  fprintf(fp,"%.0f %.0f\n",cum_rx_t,cum_tx_t);
  fclose(fp);
}
static void traffic_load(double*rx,double*tx){
  *rx=0;*tx=0; FILE*fp=fopen(TRAFFIC_FILE,"r");
  if(!fp)return; if(fscanf(fp,"%lf %lf",rx,tx)!=2){*rx=0;*tx=0;} fclose(fp);
}
static void traffic_save(double rx,double tx){
  FILE*fp=fopen(TRAFFIC_FILE,"w"); if(!fp)return;
  fprintf(fp,"%.0f %.0f\n",rx,tx); fclose(fp);
}
static void probe_servers(void);
static void* srv_thread(void*arg);

/* ================= GL 基础设施 ================= */
static int drm_fd=-1;
static struct gbm_device *gbm;
static struct gbm_surface *gsurf;
static EGLDisplay edpy; static EGLSurface esurf; static EGLContext ectx;
static uint32_t crtc_id, conn_id, cur_fb=0;
static drmModeModeInfo mode;

typedef struct { float x,y,u,v; float r,g,b,a; } vtx_t;
#define MAXV 65536
static vtx_t vbuf[MAXV]; static int nv=0;

static GLuint prog_txt=0, prog_blur=0, prog_post=0;
static GLuint vbo=0;
static GLuint atl_tex=0;
static GLuint scene_fbo=0, scene_tex=0;
static GLuint glow_fbo[2]={0,0}, glow_tex[2]={0,0};
static GLint txt_a_pos=-1, txt_a_uv=-1, txt_a_col=-1, txt_u_tex=-1, txt_u_cos=-1, txt_u_sin=-1, txt_u_scale=-1, txt_u_shift=-1;

static FT_Library ft; static FT_Face face;

static float g_fps=0.0f;
static float g_ang=1.5707963f;   /* 当前角度（弧度）：横屏基准 = +90° */
static float g_ang_t=1.5707963f;
static float g_scale=1.0f, g_scale_t=1.0f;
static float g_shift_x=0.0f, g_shift_y=0.0f;
static float g_ca=0.0022f;          /* 色差强度，抖动时放大 */
/* 传感器 */
static long gyro_x=0,gyro_y=0,gyro_z=0;
static long incli_x=0,incli_y=0;
static long magn_x=0,magn_y=0;
static double magn_heading=0.0;     /* 罗盘朝向 0..360 */
static int wifi_link=0,wifi_level=0;
#define WHIST 100
static double wifi_hist[WHIST]; static int wifi_n=0;
static int glitch_frames=0;

static void* sensor_thread(void*arg){
  (void)arg;
  for(;;){
    long v;
    if(rl("/sys/bus/iio/devices/iio:device2/in_anglvel_x_raw",&v)==0) gyro_x=v;
    if(rl("/sys/bus/iio/devices/iio:device2/in_anglvel_y_raw",&v)==0) gyro_y=v;
    if(rl("/sys/bus/iio/devices/iio:device2/in_anglvel_z_raw",&v)==0) gyro_z=v;
    if(rl("/sys/bus/iio/devices/iio:device4/in_incli_x_raw",&v)==0) incli_x=v;
    if(rl("/sys/bus/iio/devices/iio:device4/in_incli_y_raw",&v)==0) incli_y=v;
    if(rl("/sys/bus/iio/devices/iio:device3/in_magn_x_raw",&v)==0) magn_x=v;
    if(rl("/sys/bus/iio/devices/iio:device3/in_magn_y_raw",&v)==0) magn_y=v;
    {
      double h=atan2((double)magn_y,(double)magn_x)*57.2958 + 180.0;
      if(h<0)h+=360.0; if(h>=360.0)h-=360.0;
      magn_heading=h;
    }
    /* WiFi */
    {
      FILE*fp=fopen("/proc/net/wireless","r");
      if(fp){
        char line[256]; int sk=2;
        while(fgets(line,sizeof line,fp)){
          if(sk-->0) continue;
          char*q=strchr(line,':');
          if(q){
            double a=0,b=0;
            if(sscanf(q+1,"%*s %lf %lf",&a,&b)==2){ wifi_link=(int)a; wifi_level=(int)b; }
            break;
          }
        }
        fclose(fp);
      }
      if(wifi_n<WHIST) wifi_hist[wifi_n++]=(double)wifi_level;
      else { memmove(wifi_hist,wifi_hist+1,(WHIST-1)*sizeof(double)); wifi_hist[WHIST-1]=(double)wifi_level; }
    }
    /* 抖动检测 */
    {
      /* 陀螺仪抖动触发已停用 */
    }
    usleep(100000);
  }
  return NULL;
}

static float g_cos=0.0f, g_sin=1.0f;

static const char*VS_TXT=
"attribute vec2 a_pos;\n"
"attribute vec2 a_uv;\n"
"attribute vec4 a_col;\n"
"uniform float u_cos;\n"
"uniform float u_sin;\n"
"uniform float u_scale;\n"
"uniform vec2 u_shift;\n"
"varying vec2 v_uv;\n"
"varying vec4 v_col;\n"
"void main(){\n"
"  vec2 lp=a_pos-vec2(1024.0,768.0);\n"          /* 逻辑画布 2048x1536 的中心 */
"  vec2 rp=vec2(lp.x*u_cos-lp.y*u_sin, lp.x*u_sin+lp.y*u_cos);\n"
"  rp*=u_scale;\n"
"  vec2 pan=rp+vec2(768.0,1024.0)+u_shift;\n"            /* 面板 1536x2048 的中心 */
"  gl_Position=vec4(pan.x/1536.0*2.0-1.0, 1.0-pan.y/2048.0*2.0, 0.0, 1.0);\n"
"  v_uv=a_uv; v_col=a_col;\n"
"}\n";

static const char*FS_TXT=
"precision mediump float;\n"
"varying vec2 v_uv;\n"
"varying vec4 v_col;\n"
"uniform sampler2D u_tex;\n"
"void main(){\n"
"  float a=texture2D(u_tex,v_uv).r;\n"
"  gl_FragColor=vec4(v_col.rgb, v_col.a*a);\n"
"}\n";

static const char*VS_QUAD=
"attribute vec2 a_pos;\n"
"varying vec2 v_uv;\n"
"void main(){ v_uv=vec2(a_pos.x*0.5+0.5, a_pos.y*0.5+0.5); gl_Position=vec4(a_pos,0.0,1.0); }\n";

static const char*FS_BRIGHT=
"precision mediump float;\n"
"varying vec2 v_uv;\n"
"uniform sampler2D u_tex;\n"
"void main(){\n"
"  vec3 c=texture2D(u_tex,v_uv).rgb;\n"
"  float l=max(c.r,max(c.g,c.b));\n"
"  float k=smoothstep(0.35,0.85,l);\n"
"  gl_FragColor=vec4(c*k,1.0);\n"
"}\n";

static const char*FS_BLUR=
"precision mediump float;\n"
"varying vec2 v_uv;\n"
"uniform sampler2D u_tex;\n"
"uniform vec2 u_dir;\n"
"void main(){\n"
"  vec3 s=vec3(0.0);\n"
"  s+=texture2D(u_tex,v_uv-u_dir*4.0).rgb*0.051;\n"
"  s+=texture2D(u_tex,v_uv-u_dir*3.0).rgb*0.0918;\n"
"  s+=texture2D(u_tex,v_uv-u_dir*2.0).rgb*0.12245;\n"
"  s+=texture2D(u_tex,v_uv-u_dir*1.0).rgb*0.1469;\n"
"  s+=texture2D(u_tex,v_uv).rgb*0.1633;\n"
"  s+=texture2D(u_tex,v_uv+u_dir*1.0).rgb*0.1469;\n"
"  s+=texture2D(u_tex,v_uv+u_dir*2.0).rgb*0.12245;\n"
"  s+=texture2D(u_tex,v_uv+u_dir*3.0).rgb*0.0918;\n"
"  s+=texture2D(u_tex,v_uv+u_dir*4.0).rgb*0.051;\n"
"  gl_FragColor=vec4(s,1.0);\n"
"}\n";

/* CRT 后处理：扫描线按逻辑 y（= 面板 x），色差沿逻辑 x（= 面板 y） */
static const char*FS_POST=
"precision mediump float;\n"
"varying vec2 v_uv;\n"
"uniform sampler2D u_scene;\n"
"uniform sampler2D u_glow;\n"
"uniform float u_crt;\n"       /* 1=开 CRT 皮肤, 0=纯净输出 */
"uniform float u_gamt;\n"      /* 泛光强度 */
"void main(){\n"
"  vec2 uv=v_uv;\n"
"  vec2 d=uv-vec2(0.5,0.5);\n"
"  float ca=u_crt*0.0022*length(d);\n"
"  vec3 c;\n"
"  if(u_crt>0.5){\n"
"    c.r=texture2D(u_scene,uv+vec2(0.0, ca)).r;\n"
"    c.g=texture2D(u_scene,uv).g;\n"
"    c.b=texture2D(u_scene,uv-vec2(0.0, ca)).b;\n"
"  } else {\n"
"    c=texture2D(u_scene,uv).rgb;\n"
"  }\n"
"  vec3 g=texture2D(u_glow,uv).rgb;\n"
"  c+=g*u_gamt;\n"
"  if(u_crt>0.5){\n"
"    float px=uv.x*2048.0;\n"
"    float scan=(mod(px,3.0)<1.0)?0.62:1.0;\n"
"    c*=scan;\n"
"    float v=1.0-0.62*dot(d,d);\n"
"    c*=v;\n"
"  }\n"
"  gl_FragColor=vec4(c,1.0);\n"
"}\n";

static GLuint mk(GLenum t,const char*s){
  GLuint sh=glCreateShader(t);
  glShaderSource(sh,1,&s,NULL); glCompileShader(sh);
  GLint ok=0; glGetShaderiv(sh,GL_COMPILE_STATUS,&ok);
  if(!ok){char log[512];glGetShaderInfoLog(sh,512,NULL,log);fprintf(stderr,"shader err: %s\n",log);}
  return sh;
}
static GLuint mkprog(const char*vs,const char*fs){
  GLuint p=glCreateProgram();
  glAttachShader(p,mk(GL_VERTEX_SHADER,vs));
  glAttachShader(p,mk(GL_FRAGMENT_SHADER,fs));
  glLinkProgram(p);
  return p;
}

/* ---------- 字体图集 ---------- */
typedef struct{unsigned int cp;float u0,v0,u1,v1;int w,h,left,top,adv;}glyph_t;
static glyph_t glyphs[4096]; static int nglyph=0;
#define GHASH 8192
static int gtab[GHASH];
static int gtab_init=0;
static unsigned int gidx(unsigned int cp){ return (cp*2654435761u)&(GHASH-1); }
static int atlas_dirty=1;
static int atlas_dirty_y0=0, atlas_dirty_y1=ATLAS;
static unsigned char *atlas_bits=NULL;
static int atlas_x=1, atlas_y=0, atlas_rowh=0;

static void atlas_init(void){
  atlas_bits=calloc((size_t)ATLAS*ATLAS,1);
  if(!atlas_bits){ fprintf(stderr,"atlas allocation failed\n"); exit(1); }
  atlas_bits[0]=255;                 /* (0,0) 留白像素，用于画纯色矩形 */
  atlas_x=2; atlas_y=0; atlas_rowh=0;

  if(FT_Init_FreeType(&ft)){fprintf(stderr,"ft init fail\n");exit(1);}
  if(FT_New_Face(ft,FONT,0,&face)){fprintf(stderr,"font fail\n");exit(1);}
  FT_Set_Pixel_Sizes(face,0,FONTSZ);
  FT_Select_Charmap(face,FT_ENCODING_UNICODE);
}

static glyph_t* get_glyph(unsigned int cp){
  if(!gtab_init){ for(int i=0;i<GHASH;i++) gtab[i]=-1; gtab_init=1; }
  unsigned int hh=gidx(cp);
  while(gtab[hh]>=0){
    if(glyphs[gtab[hh]].cp==cp) return &glyphs[gtab[hh]];
    hh=(hh+1)&(GHASH-1);
  }
  if(nglyph>=4096) return NULL;
  if(FT_Load_Char(face,cp,FT_LOAD_RENDER)) return NULL;
  FT_GlyphSlot g=face->glyph;
  int w=g->bitmap.width, h=g->bitmap.rows;
  if(w>0&&h>0){
    if(atlas_x+w+1>=ATLAS){ atlas_x=1; atlas_y+=atlas_rowh+1; atlas_rowh=0; }
    if(atlas_y+h+1>=ATLAS){ fprintf(stderr,"atlas full\n"); return NULL; }
    for(int r=0;r<h;r++)
      memcpy(atlas_bits+(size_t)(atlas_y+r)*ATLAS+atlas_x,
             g->bitmap.buffer+(size_t)r*g->bitmap.pitch, w);
    if(atlas_y<atlas_dirty_y0) atlas_dirty_y0=atlas_y;
    if(atlas_y+h>atlas_dirty_y1) atlas_dirty_y1=atlas_y+h;
  }
  glyph_t*n=&glyphs[nglyph];
  gtab[hh]=nglyph++;
  atlas_dirty=1;
  n->cp=cp; n->w=w; n->h=h; n->left=g->bitmap_left; n->top=g->bitmap_top;
  n->adv=g->advance.x>>6;
  n->u0=(float)(atlas_x)/ATLAS;              n->v0=(float)(atlas_y)/ATLAS;
  n->u1=(float)(atlas_x+w)/ATLAS;            n->v1=(float)(atlas_y+h)/ATLAS;
  if(w>0){ atlas_x+=w+1; if(h>atlas_rowh) atlas_rowh=h; }
  return n;
}

/* ---------- 绘制 ---------- */
static void flush(void){
  if(nv==0) return;

  glUseProgram(prog_txt);
  glUniform1f(txt_u_cos,g_cos);
  glUniform1f(txt_u_sin,g_sin);
  glUniform1f(txt_u_scale,g_scale);
  glUniform2f(txt_u_shift,g_shift_x,g_shift_y);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D,atl_tex);
  glUniform1i(txt_u_tex,0);
  glBindBuffer(GL_ARRAY_BUFFER,vbo);
  glBufferData(GL_ARRAY_BUFFER,(size_t)nv*sizeof(vtx_t),vbuf,GL_DYNAMIC_DRAW);
  glEnableVertexAttribArray(txt_a_pos);
  glVertexAttribPointer(txt_a_pos,2,GL_FLOAT,GL_FALSE,sizeof(vtx_t),(void*)0);
  glEnableVertexAttribArray(txt_a_uv);
  glVertexAttribPointer(txt_a_uv,2,GL_FLOAT,GL_FALSE,sizeof(vtx_t),(void*)(2*sizeof(float)));
  glEnableVertexAttribArray(txt_a_col);
  glVertexAttribPointer(txt_a_col,4,GL_FLOAT,GL_FALSE,sizeof(vtx_t),(void*)(4*sizeof(float)));
  glDrawArrays(GL_TRIANGLES,0,nv);
  { GLenum e=glGetError(); if(e) printf("    GLERR %x\n",e); }
  nv=0;
}

/* Logical-space clipping is applied before rotation, so all orientations work. */
static int ui_clip_on=0;
static float ui_clip_x0,ui_clip_y0,ui_clip_x1,ui_clip_y1;
static void ui_clip(float x,float y,float w,float h){
  ui_clip_on=1; ui_clip_x0=x; ui_clip_y0=y; ui_clip_x1=x+w; ui_clip_y1=y+h;
}
static void ui_unclip(void){ ui_clip_on=0; }
static int ui_crop(float *x,float *y,float *w,float *h,float *u0,float *v0,float *u1,float *v1){
  if(*w<=0 || *h<=0) return 0;
  if(!ui_clip_on) return 1;
  float x0=fmaxf(*x,ui_clip_x0), y0=fmaxf(*y,ui_clip_y0);
  float x1=fminf(*x+*w,ui_clip_x1), y1=fminf(*y+*h,ui_clip_y1);
  if(x1<=x0 || y1<=y0) return 0;
  float du=*u1-*u0, dv=*v1-*v0, ox=*x,oy=*y,ow=*w,oh=*h;
  *u1=*u0+du*(x1-ox)/ow; *u0+=du*(x0-ox)/ow;
  *v1=*v0+dv*(y1-oy)/oh; *v0+=dv*(y0-oy)/oh;
  *x=x0; *y=y0; *w=x1-x0; *h=y1-y0;
  return 1;
}
static void emit(float x,float y,float w,float h,float u0,float v0,float u1,float v1,
                 unsigned int col,float alpha){
  if(!ui_crop(&x,&y,&w,&h,&u0,&v0,&u1,&v1)) return;
  if(nv+6>MAXV){ flush(); }
  float r=((col>>16)&0xff)/255.0f, g=((col>>8)&0xff)/255.0f, b=(col&0xff)/255.0f;
  vtx_t v[4]={{x,y,u0,v0,r,g,b,alpha},{x+w,y,u1,v0,r,g,b,alpha},
              {x,y+h,u0,v1,r,g,b,alpha},{x+w,y+h,u1,v1,r,g,b,alpha}};
  int idx[6]={0,1,2, 1,3,2};
  for(int i=0;i<6;i++) vbuf[nv++]=v[idx[i]];
}

static void rect(float x,float y,float w,float h,unsigned int col,float alpha){
  emit(x,y,w,h,0.0f,0.0f,0.5f/ATLAS,0.5f/ATLAS,col,alpha);
}

static int text(float x,float y,const char*s,unsigned int col,float alpha){
  float pen=x;
  const unsigned char*p=(const unsigned char*)s;
  while(*p){
    unsigned int cp=*p++;
    if(cp>=0xF0){cp=((cp&7)<<18)|((p[0]&0x3F)<<12)|((p[1]&0x3F)<<6)|(p[2]&0x3F);p+=3;}
    else if(cp>=0xE0){cp=((cp&0xF)<<12)|((p[0]&0x3F)<<6)|(p[1]&0x3F);p+=2;}
    else if(cp>=0xC0){cp=((cp&0x1F)<<6)|(p[0]&0x3F);p+=1;}
    glyph_t*g=get_glyph(cp); if(!g){continue;}
    if(g->w>0)
      emit(pen+g->left, y+(FONTSZ-g->top), (float)g->w,(float)g->h,
           g->u0,g->v0,g->u1,g->v1, col, alpha);
    pen+=g->adv;
  }
  return (int)(pen-x);
}
static void tx(int c,int r,const char*s,unsigned int col){ text(c*16.0f,r*32.0f,s,col,1.0f); }
static void tx_a(int c,int r,const char*s,unsigned int col,float a){ text(c*16.0f,r*32.0f,s,col,a); }

/* 缩放文本：sc 为缩放系数，返回宽度 */
static float text_s(float x,float y,const char*s,unsigned int col,float sc){
  float pen=x;
  const unsigned char*p=(const unsigned char*)s;
  while(*p){
    unsigned int cp=*p++;
    if(cp>=0xF0){cp=((cp&7)<<18)|((p[0]&0x3F)<<12)|((p[1]&0x3F)<<6)|(p[2]&0x3F);p+=3;}
    else if(cp>=0xE0){cp=((cp&0xF)<<12)|((p[0]&0x3F)<<6)|(p[1]&0x3F);p+=2;}
    else if(cp>=0xC0){cp=((cp&0x1F)<<6)|(p[0]&0x3F);p+=1;}
    glyph_t*g=get_glyph(cp); if(!g) continue;
    if(g->w>0)
      emit(pen+g->left*sc, y+(FONTSZ-g->top)*sc, g->w*sc, g->h*sc,
           g->u0,g->v0,g->u1,g->v1, col, 1.0f);
    pen+=g->adv*sc;
  }
  return pen-x;
}
/* 按字符类型估算宽度：中文 28*sc，ASCII 14*sc（不依赖图集是否已生成）*/
static float txt_w(const char*s,float sc){
  float w=0;
  const unsigned char*p=(const unsigned char*)s;
  while(*p){
    unsigned int cp=*p++;
    if(cp>=0xF0){p+=3; w+=28.0f*sc;}
    else if(cp>=0xE0){p+=2; w+=28.0f*sc;}
    else if(cp>=0xC0){p+=1; w+=14.0f*sc;}
    else w+=14.0f*sc;
  }
  return w;
}

static float text_s_w(const char*s,float sc){
  float w=0;
  const unsigned char*p=(const unsigned char*)s;
  while(*p){ unsigned int cp=*p++;
    if(cp>=0xF0){p+=3;} else if(cp>=0xE0){p+=2;} else if(cp>=0xC0){p+=1;}
    glyph_t*g=get_glyph(cp); if(g) w+=g->adv*sc;
  }
  return w;
}

/* 颜色线性插值 */
static unsigned int lerp_col(unsigned int a,unsigned int b,float t){
  int ar=(a>>16)&0xff, ag=(a>>8)&0xff, ab=a&0xff;
  int br=(b>>16)&0xff, bg=(b>>8)&0xff, bb=b&0xff;
  int r=(int)(ar+(br-ar)*t+0.5f);
  int g=(int)(ag+(bg-ag)*t+0.5f);
  int bl=(int)(ab+(bb-ab)*t+0.5f);
  return ((unsigned)r<<16)|((unsigned)g<<8)|(unsigned)bl;
}
/* 高度 -> 颜色：绿 → 青 → 琥珀 → 红，全程连续插值 */
static unsigned int heat(float t){
  if(t<0.0f)t=0.0f;
  if(t>1.0f)t=1.0f;
  if(t<0.45f) return lerp_col(0x0033ff66,0x0045d9e0,t/0.45f);
  if(t<0.78f) return lerp_col(0x0045d9e0,0x00d9a441,(t-0.45f)/0.33f);
  return lerp_col(0x00d9a441,0x00e0553c,(t-0.78f)/0.22f);
}

/* 用短矩形拼出圆环 */
static void ring(float cx,float cy,float r,float th,unsigned int col,float a){
  for(int i=0;i<72;i++){
    float ang=2.0f*3.14159265f*i/72.0f;
    float x=cx+cosf(ang)*r-th*0.5f;
    float y=cy+sinf(ang)*r-th*0.5f;
    rect(x,y,th+1.0f,th+1.0f,col,a);
  }
}
/* 画一条从中心出发的指针 */
static void needle(float cx,float cy,float ang_deg,float len,float th,unsigned int col){
  float rad=(ang_deg-90.0f)*3.14159265f/180.0f;
  for(float t=0;t<len;t+=th*0.7f){
    float x=cx+cosf(rad)*t-th*0.5f;
    float y=cy+sinf(rad)*t-th*0.5f;
    rect(x,y,th,th,col,0.95f);
  }
}
/* CRT 线段（用于趋势线与航电矢量图标）*/
static void wx_line(float x0,float y0,float x1,float y1,float th,unsigned int col,float alpha){
  float dx=x1-x0, dy=y1-y0;
  float dist=sqrtf(dx*dx+dy*dy);
  if(dist<0.5f){ rect(x0-th*0.5f,y0-th*0.5f,th,th,col,alpha); return; }
  float step=th*0.55f; if(step<1.0f) step=1.0f;
  int n=(int)(dist/step)+1;
  if(n>96) n=96;
  for(int i=0;i<=n;i++){
    float t=(float)i/(float)n;
    rect(x0+dx*t-th*0.5f,y0+dy*t-th*0.5f,th,th,col,alpha);
  }
}
/* CRT 几何气象符号（严格用 rect/ring/wx_line 拼装）*/
static void wx_icon(float cx,float cy,float sz,int code,float pulse){
  float r=sz*0.5f;
  if(code<0){
    /* 待机准星 */
    rect(cx-r*0.75f,cy-r*0.75f,r*1.5f,1.5f,0x001a7a38,0.75f);
    rect(cx-r*0.75f,cy+r*0.75f,r*1.5f,1.5f,0x001a7a38,0.75f);
    rect(cx-r*0.75f,cy-r*0.75f,1.5f,r*1.5f,0x001a7a38,0.75f);
    rect(cx+r*0.75f,cy-r*0.75f,1.5f,r*1.5f,0x001a7a38,0.75f);
    rect(cx-r*0.45f,cy-1.0f,r*0.9f,2.0f,0x00d9a441,0.55f+0.35f*pulse);
    rect(cx-1.0f,cy-r*0.45f,2.0f,r*0.9f,0x00d9a441,0.55f+0.35f*pulse);
    return;
  }
  if(code==0){
    /* 晴：双环太阳核心 + 8 道放射刻度 */
    ring(cx,cy,r*0.42f,2.2f,0x00d9a441,0.95f);
    rect(cx-r*0.26f,cy-r*0.26f,r*0.52f,r*0.52f,0x00d9a441,0.92f);
    rect(cx-r*0.14f,cy-r*0.14f,r*0.28f,r*0.28f,0x00e6fff0,0.75f+0.20f*pulse);
    for(int k=0;k<8;k++){
      float ang=k*(3.14159265f*0.25f);
      float x0=cx+cosf(ang)*r*0.62f, y0=cy+sinf(ang)*r*0.62f;
      float x1=cx+cosf(ang)*r*0.90f, y1=cy+sinf(ang)*r*0.90f;
      wx_line(x0,y0,x1,y1,2.2f,0x00d9a441,0.90f);
    }
    return;
  }
  if(code==1){
    /* 少云：左上角小太阳 + 右下角几何云 */
    ring(cx-r*0.30f,cy-r*0.28f,r*0.28f,2.0f,0x00d9a441,0.92f);
    rect(cx-r*0.44f,cy-r*0.42f,r*0.28f,r*0.28f,0x00d9a441,0.85f);
    rect(cx-r*0.35f,cy-r*0.02f,r*1.05f,r*0.42f,0x0045d9e0,0.90f);
    rect(cx-r*0.12f,cy-r*0.24f,r*0.62f,r*0.28f,0x0066ff99,0.85f);
    rect(cx-r*0.24f,cy+r*0.08f,r*0.84f,r*0.22f,0x0007120c,0.72f);
    return;
  }
  if(code==45||code==48){
    /* 雾：4 条交错扫描雾带 */
    for(int i=0;i<4;i++){
      float off=(i%2)?r*0.14f:-r*0.14f;
      float yy=cy-r*0.54f+(float)i*(r*0.36f);
      rect(cx-r*0.72f+off,yy,r*1.44f,3.2f,(i%2)?0x0045d9e0:0x001a7a38,0.82f);
    }
    return;
  }
  /* 其余均有云体底座 */
  unsigned int ccol=(code<=3)?0x0045d9e0:((code>=95)?0x00d9a441:0x0045d9e0);
  rect(cx-r*0.72f,cy-r*0.26f,r*1.44f,r*0.46f,ccol,0.90f);
  rect(cx-r*0.40f,cy-r*0.54f,r*0.74f,r*0.34f,ccol,0.92f);
  rect(cx-r*0.58f,cy-r*0.14f,r*1.16f,r*0.24f,0x0007120c,0.70f);
  if(code==2||code==3){
    /* 多云 / 阴 */
    rect(cx-r*0.72f,cy+r*0.28f,r*1.44f,2.0f,(code==2)?0x0033ff66:0x001a7a38,0.75f);
  } else if((code>=71&&code<=77)||code==85||code==86){
    /* 雪：十字晶点 */
    for(int i=-1;i<=1;i++){
      float sx=cx+(float)i*r*0.44f, sy=cy+r*0.48f+((i==0)?r*0.10f:0.0f);
      rect(sx-3.5f,sy-1.0f,7.0f,2.0f,0x00e6fff0,0.92f);
      rect(sx-1.0f,sy-3.5f,2.0f,7.0f,0x00e6fff0,0.92f);
    }
  } else if(code>=95){
    /* 雷雨：闪电折线 + 雨点 */
    wx_line(cx+r*0.08f,cy+r*0.16f,cx-r*0.16f,cy+r*0.46f,2.6f,0x00d9a441,0.98f);
    wx_line(cx-r*0.16f,cy+r*0.46f,cx+r*0.12f,cy+r*0.46f,2.6f,0x00d9a441,0.98f);
    wx_line(cx+r*0.12f,cy+r*0.46f,cx-r*0.10f,cy+r*0.84f,2.6f,0x00e0553c,0.98f);
    rect(cx-r*0.52f,cy+r*0.42f,2.5f,r*0.28f,0x0045d9e0,0.85f);
    rect(cx+r*0.44f,cy+r*0.42f,2.5f,r*0.28f,0x0045d9e0,0.85f);
  } else {
    /* 雨 / 阵雨 / 毛毛雨 */
    for(int i=-1;i<=1;i++){
      float rx0=cx+(float)i*r*0.42f, ry0=cy+r*0.32f;
      wx_line(rx0,ry0,rx0-r*0.12f,ry0+r*0.38f,2.4f,0x0045d9e0,0.92f);
    }
  }
}



/* ---------- 屏幕键盘（WiFi 密码）---------- */
#define KB_ROWS 4
#define KB_COLS 10
static const char kb_map[KB_ROWS][KB_COLS+1]={
  "1234567890",
  "qwertyuiop",
  "asdfghjkl@",
  "zxcvbnm._-",
};
static const char* kb_key(int r,int c){
  static char b[2];
  if(r<0||r>=KB_ROWS||c<0||c>=KB_COLS) return NULL;
  b[0]=kb_map[r][c]; b[1]=0;
  return b;
}
static char wifi_pwd[65]="";
static char wifi_pwd_for[34]="";

/* ---------- WiFi 管理 ---------- */
#define WMAX 12
static char wifi_ssid[WMAX][33];
static int  wifi_sig[WMAX];
static int  wifi_sec[WMAX];
static int  wifi_cnt=0;
static char wifi_cur[33]="";
static int  wifi_cur_sig=0;
static char wifi_ip[24]="";
static int  wifi_scanning=0;
static int  wifi_need_scan=1;
static volatile int wifi_dhcp_kick=0;   /* 切网后需要重新 DHCP */
static int  wifi_prev_id=-1;          /* 切换前的网络 id，用于回退 */
static long long wifi_switch_t=0;     /* 切换时刻 */
static volatile int wifi_switch_pending=0;  /* 切换中，等待 IP */

/* Reserved pages have no networking, credentials, decoder, or media worker.
 * Empty list state is retained solely for the shared evdev scroll module. */
static int song_cnt=0, bv_cnt=0, bv_scroll=0;
static float bv_spx=0.0f, mu_off=0.0f, scroll_vel=0.0f;
static int g_touch_down=0, g_boost=0;
static long long bench_scroll_until=0;
static void scroll_by(float dy);
enum { media_active=0 };

/* ---------- 天气与位置 ---------- */
static float wx_temp=-999, wx_tmax=-999, wx_tmin=-999, wx_hum=0, wx_wind=0, wx_feels=-999;
static int   wx_code=-1, wx_pop=0;
static char  wx_city[32]="", wx_region[32]="", wx_desc[24]="", wx_update[24]="";
static int   wx_manual=0;   /* 手动指定位置，不再走 IP 定位 */
static volatile int wx_dirty=0;   /* 城市切换后立即刷新 */
/* 可选城市（控制页点击循环切换）*/
typedef struct{ const char*city; const char*prov; float lat, lon; } city_t;
static const city_t cities[]={{"Configured","",0.0f,0.0f}};
#define NCITY ((int)(sizeof(cities)/sizeof(cities[0])))
static int city_idx=0;


static int   wx_nday=0;
static char  wx_dlabel[3][12];        /* 今天/明天/周X + 日期 */
static float wx_dmax[3]={0}, wx_dmin[3]={0};
static int   wx_dcode[3]={0};
static char  wx_sunrise[8]="", wx_sunset[8]="";
static int   wx_ok=0;
static float wx_lat=0.0f, wx_lon=0.0f; /* No location without explicit configuration. */
/* Location is not guessed, persisted, or recovered from a previous user. */

static void wx_load(void){
  /* Unsupported legacy integration: intentionally unavailable in this release. */
  return;
}
static void wx_save(void){
  /* Unsupported legacy integration: intentionally unavailable in this release. */
  return;
}
static void city_set(int idx){
  /* Unsupported legacy integration: intentionally unavailable in this release. */
  (void)idx; return;
}

static const char* wmo_desc(int c){
  if(c==0) return "晴";
  if(c==1) return "少云";
  if(c==2) return "多云";
  if(c==3) return "阴";
  if(c==45||c==48) return "雾";
  if(c>=51&&c<=55) return "毛毛雨";
  if(c==56||c==57) return "冻雨";
  if(c>=61&&c<=65) return "雨";
  if(c==66||c==67) return "冻雨";
  if(c>=71&&c<=75) return "雪";
  if(c==77) return "米雪";
  if(c>=80&&c<=82) return "阵雨";
  if(c==85||c==86) return "阵雪";
  if(c>=95) return "雷雨";
  return "未知";
}

/* 从缓冲区里找 "key": 后面的数字 */
static int jnum(const char*src,const char*key,float*out){
  const char*p=strstr(src,key);
  if(!p) return 0;
  p=strchr(p,':');
  if(!p) return 0;
  p++;
  while(*p==' '||*p=='['||*p=='"'||*p=='\t') p++;
  *out=(float)atof(p);
  return 1;
}
/* 从缓冲区里找 "key":"字符串" */
static int jstr(const char*src,const char*key,char*out,int outsz){
  const char*p=strstr(src,key);
  if(!p) return 0;
  p=strchr(p,':');
  if(!p) return 0;
  p=strchr(p,'"');
  if(!p) return 0;
  p++;
  int i=0;
  while(*p && *p!='"' && i<outsz-1) out[i++]=*p++;
  out[i]=0;
  return i>0;
}

/* 解析数字数组 "key":[a,b,c] */
static int jarr(const char*src,const char*key,float*out,int maxn){
  const char*p=strstr(src,key);
  if(!p) return 0;
  p=strchr(p,':');
  if(!p) return 0;
  p++;
  while(*p==' ')p++;
  if(*p!='[') return 0;
  p++;
  int n=0;
  while(*p && *p!=']' && n<maxn){
    while(*p==' '||*p==',')p++;
    if(*p==']'||!*p) break;
    out[n++]=(float)atof(p);
    while(*p && *p!=',' && *p!=']')p++;
  }
  return n;
}
/* 解析字符串数组 "key":["..",".."] */
static int jsarr(const char*src,const char*key,char out[][24],int maxn){
  const char*p=strstr(src,key);
  if(!p) return 0;
  p=strchr(p,':');
  if(!p) return 0;
  p=strchr(p,'[');
  if(!p) return 0;
  p++;
  int n=0;
  while(*p && *p!=']' && n<maxn){
    while(*p && *p!='"' && *p!=']')p++;
    if(*p==']'||!*p) break;
    p++;
    int i=0;
    while(*p && *p!='"' && i<23) out[n][i++]=*p++;
    out[n][i]=0;
    n++;
    while(*p && *p!='"')p++;
    if(*p=='"')p++;
  }
  return n;
}




/* The sole optional network integration uses a fixed HTTPS endpoint and
 * bounded output. Configuration values never pass through a shell, curl's
 * per-user configuration is disabled, and responses are never logged. */
static int weather_fetch(const char*url,char*out,size_t size){
  if(!mp_cfg.enable_weather || !mp_cfg.have_weather_coordinates || size<2) return -1;
  int descriptors[2];
  if(pipe2(descriptors,O_CLOEXEC)<0) return -1;
  posix_spawn_file_actions_t actions;
  int rc=posix_spawn_file_actions_init(&actions);
  if(rc){ close(descriptors[0]); close(descriptors[1]); return -1; }
  rc=posix_spawn_file_actions_adddup2(&actions,descriptors[1],STDOUT_FILENO);
  if(!rc) rc=posix_spawn_file_actions_addclose(&actions,descriptors[0]);
  if(!rc) rc=posix_spawn_file_actions_addclose(&actions,descriptors[1]);
  if(!rc) rc=posix_spawn_file_actions_addopen(&actions,STDERR_FILENO,"/dev/null",O_WRONLY,0);
  char*args[]={"/usr/bin/curl","--disable","--silent","--fail","--proto","=https",
    "--proto-redir","=https","--connect-timeout","5","--max-time","12",
    "--max-filesize","8192","--url",(char*)url,NULL};
  pid_t child=-1;
  if(!rc) rc=posix_spawn(&child,args[0],&actions,NULL,args,environ);
  posix_spawn_file_actions_destroy(&actions);
  close(descriptors[1]);
  if(rc){ close(descriptors[0]); return -1; }
  FILE*stream=fdopen(descriptors[0],"r");
  size_t n=0; int overflow=0,failed=0;
  if(stream){
    n=fread(out,1,size-1,stream);
    if(n==size-1) overflow=fgetc(stream)!=EOF;
    failed=ferror(stream);
    fclose(stream);
  }else{ close(descriptors[0]); kill(child,SIGTERM); failed=1; }
  int status=0;
  pid_t waited;
  do { waited=waitpid(child,&status,0); } while(waited<0 && errno==EINTR);
  if(failed || overflow || waited!=child || !WIFEXITED(status) || WEXITSTATUS(status)!=0){ out[0]=0; return -1; }
  out[n]=0;
  return (int)n;
}

static void* weather_thread(void*arg){
  (void)arg;
  char url[512], buf[8192];
  if(!mp_cfg.enable_weather || !mp_cfg.have_weather_coordinates) return NULL;
  for(;;){
    /* Location is supplied explicitly in the environment; never IP-located. */
    /* 天气 */
    if(mp_cfg.enable_weather && mp_cfg.have_weather_coordinates){
      snprintf(url,sizeof url,
        "https://api.open-meteo.com/v1/forecast?latitude=%.3f&longitude=%.3f"
        "&current=temperature_2m,apparent_temperature,relative_humidity_2m,weather_code,wind_speed_10m"
        "&daily=temperature_2m_max,temperature_2m_min,weather_code,precipitation_probability_max,sunrise,sunset"
        "&timezone=auto&forecast_days=3",wx_lat,wx_lon);
      int received=weather_fetch(url,buf,sizeof buf);
      if(received>0){
        float v;
        int good=0;
        /* 必须跳过 current_units / daily_units，否则会匹配到单位字符串 "°C" */
        const char*pc=strstr(buf,"\"current\":{");
        const char*pd=strstr(buf,"\"daily\":{");
        if(pc){
          if(jnum(pc,"\"temperature_2m\":",&v)){ wx_temp=v; good=1; }
          if(jnum(pc,"\"apparent_temperature\":",&v)) wx_feels=v;
          if(jnum(pc,"\"relative_humidity_2m\":",&v)) wx_hum=v;
          if(jnum(pc,"\"wind_speed_10m\":",&v)) wx_wind=v/3.6f;   /* km/h -> m/s */
          if(jnum(pc,"\"weather_code\":",&v)) wx_code=(int)v;
        }
        if(pd){
          float arr[4];
          if(jarr(pd,"\"temperature_2m_max\"",arr,3)>0){ wx_tmax=arr[0]; wx_dmax[0]=arr[0]; wx_dmax[1]=arr[1]; wx_dmax[2]=arr[2]; }
          if(jarr(pd,"\"temperature_2m_min\"",arr,3)>0){ wx_tmin=arr[0]; wx_dmin[0]=arr[0]; wx_dmin[1]=arr[1]; wx_dmin[2]=arr[2]; }
          if(jarr(pd,"\"precipitation_probability_max\"",arr,3)>0) wx_pop=(int)arr[0];
          if(jarr(pd,"\"weather_code\"",arr,3)>0){ wx_dcode[0]=(int)arr[0]; wx_dcode[1]=(int)arr[1]; wx_dcode[2]=(int)arr[2]; }
          /* 日期 -> 周几 */
          char tbuf[3][24];
          int nd=jsarr(pd,"\"time\"",tbuf,3);
          wx_nday=nd;
          for(int i=0;i<nd;i++){
            int yy=0,mm=0,dd=0;
            if(sscanf(tbuf[i],"%d-%d-%d",&yy,&mm,&dd)==3){
              struct tm tt; memset(&tt,0,sizeof tt);
              tt.tm_year=yy-1900; tt.tm_mon=mm-1; tt.tm_mday=dd;
              time_t gt=timegm(&tt);
              struct tm*gtm=gmtime(&gt);
              static const char*wd[]={"日","一","二","三","四","五","六"};
              const char*pre = (i==0)?"今天":((i==1)?"明天":"");
              if(pre[0]) snprintf(wx_dlabel[i],12,"%s",pre);
              else snprintf(wx_dlabel[i],12,"周%s",wd[gtm?gtm->tm_wday:0]);
            }
          }
          /* 日出日落 */
          char sbuf[3][24];
          if(jsarr(pd,"\"sunrise\"",sbuf,3)>0 && strlen(sbuf[0])>=16)
            snprintf(wx_sunrise,sizeof wx_sunrise,"%s",sbuf[0]+11);
          if(jsarr(pd,"\"sunset\"",sbuf,3)>0 && strlen(sbuf[0])>=16)
            snprintf(wx_sunset,sizeof wx_sunset,"%s",sbuf[0]+11);
        }
        if(good){
          wx_ok=1;
          snprintf(wx_desc,sizeof wx_desc,"%s",wmo_desc(wx_code));
          time_t t=time(NULL); struct tm tm; localtime_r(&t,&tm);
          snprintf(wx_update,sizeof wx_update,"%02d:%02d",tm.tm_hour,tm.tm_min);
        }
      }
    }
    /* Retry failed forecasts after 60 seconds; otherwise refresh at 15 minutes. */
    {
      int wait=(wx_ok && wx_city[0])?900:60;
      for(int i=0;i<wait;i+=5){ sleep(5); if(wx_dirty) break; }
    }
  }
  return NULL;
}

/* ---------- 字符雨 ---------- */
#define RAIN_COLS 43
static float rain_pos[RAIN_COLS], rain_spd[RAIN_COLS];
static int rain_init=0;
static const char*rain_ch[]={"ア","イ","ウ","エ","オ","カ","キ","ク","ケ","コ","サ","シ","ス","セ","ソ",
 "タ","チ","ツ","テ","ト","ナ","ニ","ヌ","ネ","ノ","ハ","ヒ","フ","ヘ","ホ","マ","ミ","ム","メ","モ",
 "ヤ","ユ","ヨ","ラ","リ","ル","レ","ロ","ワ","ン","0","1","2","3","4","5","6","7","8","9","Z","X"};
#define RAIN_N ((int)(sizeof(rain_ch)/sizeof(rain_ch[0])))

static void draw_rain(float dt){
  if(!rain_init){
    for(int i=0;i<RAIN_COLS;i++){
      rain_pos[i]=(float)(rand()%ROWS)-4.0f;
      rain_spd[i]=6.0f+(rand()%100)/10.0f;
    }
    rain_init=1;
  }
  for(int i=0;i<RAIN_COLS;i++){
    float x=i*48.0f+10.0f;
    /* 左列面板 24..624，右列 1040..1740 —— 完全被遮挡的列不画 */
    if(x>16.0f&&x<632.0f) continue;
    if(x>1032.0f&&x<1748.0f) continue;
    int head=(int)rain_pos[i];
    for(int k=0;k<14;k++){
      int r=head-k;
      if(r<0||r>=ROWS) continue;
      unsigned int col;
      if(k==0) col=0x0080ffb8; else if(k<2) col=0x0038c068;
      else if(k<4) col=0x001e8a48; else if(k<8) col=0x00125830; else col=0x000c341c;
      float a=(k==0)?0.9f:(k<4?0.55f:0.35f);
      int idx=(i*13+k*7+(int)rain_pos[i])%RAIN_N; if(idx<0)idx=-idx;
      text(x,r*32.0f,rain_ch[idx],col,a);
    }
    rain_pos[i]+=rain_spd[i]*dt;
    if((int)rain_pos[i]-14>ROWS){
      rain_pos[i]=-(float)(rand()%30);
      rain_spd[i]=6.0f+(rand()%100)/10.0f;
    }
  }
}


/* ---------- 麦克风频谱（替代右侧十六进制流）---------- */
#define NBAR 14
#define FFTN 512
#define AUDIO_SR 48000.0f
static float bar_lvl[NBAR];        /* 0..1 平滑后的柱高 */
static float bar_peak[NBAR];       /* 峰值保持 */
static int16_t audio_buf[FFTN];
static int audio_n=0;
static float re[FFTN], im[FFTN];
static float hann[FFTN];

static void audio_init(void){
  for(int i=0;i<FFTN;i++) hann[i]=0.5f-0.5f*cosf(2.0f*3.14159265f*i/(FFTN-1));
}
static void fft64(void){
  /* 位反转 */
  for(int i=1,j=0;i<FFTN;i++){
    int bit=FFTN>>1;
    for(;j&bit;bit>>=1) j^=bit;
    j^=bit;
    if(i<j){
      float t=re[i];re[i]=re[j];re[j]=t;
      t=im[i];im[i]=im[j];im[j]=t;
    }
  }
  for(int len=2;len<=FFTN;len<<=1){
    float ang=-2.0f*3.14159265f/len;
    float wr=cosf(ang), wi=sinf(ang);
    for(int i=0;i<FFTN;i+=len){
      float cr=1.0f, ci=0.0f;
      for(int k=0;k<len/2;k++){
        float ur=re[i+k], ui=im[i+k];
        float vr=re[i+k+len/2]*cr-im[i+k+len/2]*ci;
        float vi=re[i+k+len/2]*ci+im[i+k+len/2]*cr;
        re[i+k]=ur+vr; im[i+k]=ui+vi;
        re[i+k+len/2]=ur-vr; im[i+k+len/2]=ui-vi;
        float ncr=cr*wr-ci*wi, nci=cr*wi+ci*wr; cr=ncr; ci=nci;
      }
    }
  }
}
static void spectrum_push(int16_t sample){
  audio_buf[audio_n++]=sample;
  if(audio_n<FFTN) return;
  audio_n=0;
  /* 去掉 DC 偏置，否则 0Hz 分量会顶满第一根柱 */
  {
    float mean=0.0f;
    for(int i=0;i<FFTN;i++) mean+=(float)audio_buf[i];
    mean/=(float)FFTN;
    for(int i=0;i<FFTN;i++){
      re[i]=((float)audio_buf[i]-mean)*hann[i];
      im[i]=0.0f;
    }
  }
  fft64();
  /* 对数分组：0..31 -> NBAR 段 */
  for(int b=0;b<NBAR;b++){
    /* 按人声频段 80Hz~6000Hz 对数分布（bin 宽 = SR/FFTN = 93.75Hz）*/
    const float f0=80.0f, f1=6000.0f;
    float ratio=f1/f0;
    float binw=AUDIO_SR/(float)FFTN;
    int lo=(int)(f0*powf(ratio,(float)b/NBAR)/binw);
    int hi=(int)(f0*powf(ratio,(float)(b+1)/NBAR)/binw);
    if(lo<1) lo=1;
    if(hi<=lo) hi=lo+1;
    if(hi>FFTN/2-1) hi=FFTN/2-1;
    float mag=0;
    for(int k=lo;k<hi;k++){
      float m=sqrtf(re[k]*re[k]+im[k]*im[k]);
      if(m>mag) mag=m;
    }
    /* 折算成幅度：FFT 幅值 / (N/2)，再补汉宁窗 2 倍增益 */
    float amp=mag/((float)FFTN*0.5f)*2.0f;
    /* dBFS：满量程 32768 */
    float db=20.0f*log10f(amp/32768.0f+1e-9f);
    /* 绝对标度：-45dBFS 归零，-10dBFS 满格 */
    float raw=(db+45.0f)/35.0f;
    if(raw<0.0f)raw=0.0f;
    if(raw>1.0f)raw=1.0f;
    /* 固定标度 + 频率补偿：高频天然衰减，按位置给 1.0~1.6 的补偿系数，
       这样各柱子处在同一量级，又不会像 AGC 那样把正常说话顶到满格 */
    float boost=1.0f+0.6f*((float)b/(float)(NBAR-1));
    float v=raw*boost;
    if(v<0.0f)v=0.0f;
    if(v>1.0f)v=1.0f;
    if(v>bar_lvl[b]) bar_lvl[b]=bar_lvl[b]*0.4f+v*0.6f;   /* 快起 */
    else bar_lvl[b]*=0.86f;                                /* 慢落 */
    if(bar_lvl[b]<0.025f) bar_lvl[b]=0.025f;
    if(bar_lvl[b]>bar_peak[b]) bar_peak[b]=bar_lvl[b];
    else bar_peak[b]-=0.006f;
    if(bar_peak[b]<0)bar_peak[b]=0;
  }
}
static void* audio_thread(void*arg){
  (void)arg;
  if(!mp_cfg.enable_microphone) return NULL;
  audio_init();
  for(;;){
    FILE*pp=popen("arecord -D hw:0,0 -f S16_LE -r 48000 -c 2 -t raw 2>/dev/null","r");
    if(!pp){ sleep(5); continue; }
    unsigned char buf[4096];
    while(1){
      size_t n=fread(buf,1,sizeof buf,pp);
      if(n<4) break;
      for(size_t i=0;i+3<n;i+=4){
        int16_t l=(int16_t)(buf[i]|(buf[i+1]<<8));   /* 左声道 */
        spectrum_push(l);
      }
    }
    pclose(pp);
    sleep(2);
  }
  return NULL;
}

/* ---------- 十六进制数据流 ---------- */
static unsigned int hex_rot=1;
static void draw_hex(void){
  static const char hx[]="0123456789ABCDEF";
  for(int r=3;r<ROWS-3;r++){
    char line[40]; int p=0;
    unsigned int sd=(unsigned int)(r*2654435761u + hex_rot*40503u);
    for(int g=0;g<5;g++){
      sd=sd*1103515245u+12345u;
      line[p++]=hx[(sd>>16)&0xF]; line[p++]=hx[(sd>>20)&0xF];
      if(g<4) line[p++]=' ';
    }
    line[p]=0;
    unsigned int c=(r%7==0)?0x002a9a58:0x00134a26;
    text(1748.0f,r*32.0f,line,c,(r%7==0)?0.9f:0.6f);
  }
  hex_rot++;
}

static int page=0;
static int g_fast_scroll=1;
static GLuint scroll_bg_tex=0;
static int scroll_bg_valid=0, scroll_bg_page=-1;
static long long scroll_bg_last_ms=0;
static volatile int cap_req=0;
static int g_do_bloom=1;
static int g_crt_on=0;      /* CRT 后处理开关: 0=直接输出(省电) 1=全效果 */
static int g_direct=1;      /* CRT 关闭时直接绘入非扫描 BO，省一次全屏采样 */
#define HISTN 90
static double cpu_hist[HISTN]; static int hist_n=0;

/* ---------- GPU 利用率（由 rc6 驻留推算）---------- */
static int    gpu_util=0, gpu_freq=0, gpu_max=600;
static double gpu_hist[HISTN]; static int gpu_hn=0;
static long   gpu_rc6=0;
static long long gpu_t=0;

static void gpu_sample(void){
  long rc6=0, f=0, mx=0;
  if(rl("/sys/class/drm/card0/power/rc6_residency_ms",&rc6)!=0) return;
  if(rl("/sys/class/drm/card0/gt_cur_freq_mhz",&f)==0) gpu_freq=(int)f;
  if(rl("/sys/class/drm/card0/gt_max_freq_mhz",&mx)==0) gpu_max=(int)mx;
  long long now=nowms();
  if(gpu_t>0 && now>gpu_t){
    double dt=(double)(now-gpu_t);
    double idle=(double)(rc6-gpu_rc6);
    double busy=100.0*(1.0-idle/dt);
    if(busy<0)busy=0; if(busy>100)busy=100;
    gpu_util=(int)(busy+0.5);
    if(gpu_hn<HISTN) gpu_hist[gpu_hn++]=busy;
    else { memmove(gpu_hist,gpu_hist+1,(HISTN-1)*sizeof(double)); gpu_hist[HISTN-1]=busy; }
  }
  gpu_rc6=rc6; gpu_t=now;
}
static char top_txt[6][64]; static int top_n=0;
static float top_cpu[6]; static int top_mem[6];

/* ---------- 仪表盘场景 ---------- */
#ifdef MINSCENE
static void draw_scene(float dt){
  (void)dt;
  rect(100,100,400,200,0x0033ff66,1.0f);
  text(120,120,"TEST 测试 ABC",0x00ffffff,1.0f);
}
#else
/* ---------- 终端页 (page 6) 辅助绘制函数 ---------- */
static void term_panel(float x,float y,float w,float h,unsigned int c_tl,unsigned int c_br){
  rect(x,y,w,h,0x00050b08,0.92f);
  rect(x,y,w,2.0f,c_tl,0.85f);
  rect(x,y+h-2.0f,w,2.0f,0x001a7a38,0.85f);
  rect(x,y,2.0f,h,0x001a7a38,0.85f);
  rect(x+w-2.0f,y,2.0f,h,c_br,0.68f);
  rect(x+4.0f,y+4.0f,w-8.0f,1.0f,0x001a7a38,0.34f);
  rect(x+4.0f,y+h-5.0f,w-8.0f,1.0f,0x001a7a38,0.34f);
  rect(x+4.0f,y+4.0f,1.0f,h-8.0f,0x001a7a38,0.34f);
  rect(x+w-5.0f,y+4.0f,1.0f,h-8.0f,c_br,0.28f);
  rect(x,y,20.0f,3.5f,c_tl,0.95f); rect(x,y,3.5f,20.0f,c_tl,0.95f);
  rect(x+w-20.0f,y,20.0f,3.5f,c_br,0.95f); rect(x+w-3.5f,y,3.5f,20.0f,c_br,0.95f);
  rect(x,y+h-3.5f,20.0f,3.5f,c_br,0.95f); rect(x,y+h-20.0f,3.5f,20.0f,c_br,0.95f);
  rect(x+w-20.0f,y+h-3.5f,20.0f,3.5f,c_tl,0.95f); rect(x+w-3.5f,y+h-20.0f,3.5f,20.0f,c_tl,0.95f);
}

static void term_dash(float x0,float x1,float y){
  for(float dx=x0; dx<x1-4.0f; dx+=11.0f)
    rect(dx,y,6.0f,2.0f,0x001a7a38,0.75f);
}

static void term_dots(float x0,float x1,float y){
  for(float dx=x0; dx<x1-2.0f; dx+=8.0f)
    rect(dx,y,2.5f,2.0f,0x001a7a38,0.52f);
}

static void term_led(float x,float y,float w,float h,unsigned int col,float alpha){
  rect(x,y,w,h,col,alpha);
  if(w>=6.0f && h>=6.0f)
    rect(x+2.0f,y+2.0f,w-4.0f,h-4.0f,0x00e6fff0,alpha*0.50f);
}

static void term_bar(float bx,float by,float bw,float bh,int nseg,float frac){
  if(nseg<1) nseg=1;
  if(frac<0.0f) frac=0.0f; if(frac>1.0f) frac=1.0f;
  rect(bx-2.0f,by-1.5f,bw+4.0f,bh+3.0f,0x001a7a38,0.75f);
  rect(bx-1.0f,by-0.5f,bw+2.0f,bh+1.0f,0x00040906,1.0f);
  float st=bw/(float)nseg;
  for(int s=0;s<nseg;s++){
    float sf=(float)(s+1)/(float)nseg;
    float sx=bx+(float)s*st+1.0f, sw=st-2.0f;
    if(sw<1.5f) sw=1.5f;
    if(frac>0.005f && ((float)s/(float)nseg)<frac){
      rect(sx,by,sw,bh,heat(sf*0.92f),0.95f);
      if(bh>=7.0f) rect(sx,by+2.0f,sw,bh-4.0f,0x00e6fff0,0.22f);
    } else {
      rect(sx,by+1.5f,sw,bh-3.0f,0x000b1d13,0.88f);
    }
  }
}

static void term_spark(float gx,float gy,float gw,float gh,const double*hist,int hn,int cols,int segs){
  rect(gx,gy,gw,gh,0x00030705,0.96f);
  rect(gx,gy,gw,1.0f,0x001a7a38,0.55f);
  rect(gx,gy+gh-1.0f,gw,1.0f,0x001a7a38,0.55f);
  term_dots(gx+4.0f,gx+gw-4.0f,gy+gh*0.5f);
  if(cols<1||segs<1||hn<=0) return;
  float col_step=gw/(float)cols;
  float seg_pitch=(gh-8.0f)/(float)segs;
  float seg_h=seg_pitch-2.0f;
  if(seg_h<2.0f) seg_h=2.0f;
  for(int i=0;i<cols && i<hn;i++){
    int idx=(hn<cols)?i:(hn-cols+i);
    float val=(float)(hist[idx]/100.0);
    if(val<0.0f) val=0.0f; if(val>1.0f) val=1.0f;
    int on_n=(int)(val*(float)segs+0.5f);
    if(val>0.01f && on_n<1) on_n=1;
    if(on_n>segs) on_n=segs;
    float cx=gx+(float)i*col_step+1.5f, cw=col_step-3.0f;
    if(cw<1.5f) cw=1.5f;
    for(int s=0;s<segs;s++){
      float sy=gy+gh-4.0f-(float)(s+1)*seg_pitch+1.0f;
      if(s<on_n) rect(cx,sy,cw,seg_h,heat((float)(s+1)/(float)segs),0.92f);
      else       rect(cx,sy,cw,seg_h,0x00091610,0.42f);
    }
    if(on_n>0){
      float top_y=gy+gh-4.0f-(float)on_n*seg_pitch+1.0f;
      rect(cx,top_y,cw,2.5f,0x00e6fff0,0.70f);
    }
  }
}

static void term_trunc(const char*src,char*dst,size_t dsz,float sc,float max_px){
  if(!dst||dsz==0) return;
  if(!src||!src[0]){ snprintf(dst,dsz,"--"); return; }
  const unsigned char*sp=(const unsigned char*)src;
  size_t di=0;
  float cw=0.0f;
  while(*sp && di+5<dsz){
    if(*sp=='\n'||*sp=='\r'){ sp++; continue; }
    int cl=1; float adv=14.0f*sc;
    if(*sp>=0xF0){ cl=4; adv=28.0f*sc; }
    else if(*sp>=0xE0){ cl=3; adv=28.0f*sc; }
    else if(*sp>=0xC0){ cl=2; adv=14.0f*sc; }
    int ok=1;
    for(int k=1;k<cl;k++) if(!sp[k]){ ok=0; break; }
    if(!ok) break;
    if(cw+adv>max_px){
      if(di+3<dsz){ dst[di++]='.'; dst[di++]='.'; }
      break;
    }
    for(int k=0;k<cl;k++) dst[di++]=(char)*sp++;
    cw+=adv;
  }
  dst[di]=0;
  if(di==0) snprintf(dst,dsz,"--");
}

static void draw_terminal_page(const struct tm*tm_now){
  char tb[256], nb[128];
  long long ms=nowms();
  float pulse=0.5f+0.5f*sinf((float)(ms%62831L)*0.005f);
  int blink=((ms/500L)%2)==0;

  /* ---- 本地快照共享数据（非阻塞） ---- */
  int hn=0, gn=0, tn=0;
  double chist[HISTN], ghist[HISTN];
  char tc[6][64]; float tcpu[6]; int tmem[6];
  srv_t s_snap[NAS_N];
  pthread_mutex_lock(&srv_lk);
  hn=hist_n; if(hn>HISTN) hn=HISTN; if(hn>0) memcpy(chist,cpu_hist,(size_t)hn*sizeof(double));
  gn=gpu_hn; if(gn>HISTN) gn=HISTN; if(gn>0) memcpy(ghist,gpu_hist,(size_t)gn*sizeof(double));
  tn=top_n; if(tn>6) tn=6;
  if(tn>0){ memcpy(tc,top_txt,sizeof(tc)); memcpy(tcpu,top_cpu,sizeof(tcpu)); memcpy(tmem,top_mem,sizeof(tmem)); }
  memcpy(s_snap,srvs,sizeof(s_snap));
  pthread_mutex_unlock(&srv_lk);

  int cnt_c=(ncpu>0 && ncpu<=8)?ncpu:4;
  int disp_c=(cnt_c<4)?cnt_c:4;
  double csum=0.0;
  for(int i=0;i<cnt_c;i++) csum+=cpu_pct[i];
  float cavg=(cnt_c>0)?(float)(csum/(double)cnt_c):0.0f;

  int ram_pct=(mem_t>0.0)?(int)(mem_u/mem_t*100.0+0.5):-1;
  int swp_pct=(swp_t>0.0)?(int)(swp_u/swp_t*100.0+0.5):-1;
  int dsk_pct=(dk_t>0.0)?(int)(dk_u/dk_t*100.0+0.5):-1;
  int svc_up=0;
  for(int i=0;i<6;i++) if(svc_on[i]) svc_up++;
  int nodes_up=0;
  for(int i=0;i<NAS_N;i++) if(s_snap[i].up) nodes_up++;

  int has_wifi=(wifi_cur[0]!=0);
  int thermal_warn=(t_soc>=75);
  int power_crit=(soc_pct<=12 && !chg_online);
  int safe_mode=(t_soc>=78 || power_crit || svc_up<4);
  int sys_ready=(mem_t>0.0 && !safe_mode);
  int sys_online=(has_wifi && !safe_mode);

  int hscore=100;
  if(cavg>85.0f) hscore-=12; else if(cavg>65.0f) hscore-=5;
  if(loadv[0]>(double)cnt_c*1.5) hscore-=10;
  if(ram_pct>=90) hscore-=15; else if(ram_pct>=75) hscore-=6;
  if(t_soc>=75) hscore-=18; else if(t_soc>=62) hscore-=6;
  if(soc_pct<=15 && !chg_online) hscore-=18;
  if(svc_up<6) hscore-=(6-svc_up)*5;
  if(!has_wifi) hscore-=10;
  if(nodes_up==0) hscore-=6;
  if(hscore<0) hscore=0;

  /* ---- CRT 全区底板与扫描线（避开顶栏 y<62、底栏 y>1470、右侧频谱 x>=1738）---- */
  rect(20.0f,64.0f,1712.0f,1404.0f,0x00040806,1.0f);
  for(float sy=72.0f;sy<1464.0f;sy+=14.0f)
    rect(24.0f,sy,1704.0f,2.0f,0x0008160f,0.38f);

  /* ---- 顶遥测条 (x=24..1728, y=68..112) ---- */
  {
    rect(24.0f,68.0f,1704.0f,44.0f,0x0007120c,0.95f);
    rect(24.0f,68.0f,1704.0f,2.0f,0x001a7a38,0.90f);
    rect(24.0f,110.0f,1704.0f,2.0f,0x0045d9e0,0.68f);
    rect(24.0f,68.0f,16.0f,4.0f,0x0045d9e0,1.0f); rect(24.0f,68.0f,4.0f,18.0f,0x0045d9e0,1.0f);
    rect(1712.0f,68.0f,16.0f,4.0f,0x0033ff66,1.0f); rect(1724.0f,68.0f,4.0f,18.0f,0x0033ff66,1.0f);

    unsigned int lcol=safe_mode?0x00e0553c:(sys_online?0x0033ff66:0x00d9a441);
    term_led(40.0f,81.0f,15.0f,17.0f,lcol,0.55f+0.45f*pulse);
    text_s(66.0f,79.0f,"TERM-07 // SYSTEM TERMINAL & DIAGNOSTICS",0x0045d9e0,0.80f);

    rect(672.0f,76.0f,2.0f,28.0f,0x001a7a38,0.70f);
    text_s(688.0f,80.0f,"device: diagnostics --read-only",0x0033ff66,0.70f);
    if(blink) rect(1106.0f,81.0f,10.0f,18.0f,0x0033ff66,0.92f);

    int up=(int)up_s;
    snprintf(tb,sizeof tb,"UP %dd %02dh%02dm // %.0f FPS // %s",
             up/86400,(up%86400)/3600,(up%3600)/60,g_fps,has_wifi?"ONLINE":"OFFLINE");
    float rw=txt_w(tb,0.72f);
    text_s(1712.0f-rw,80.0f,tb,has_wifi?0x0033ff66:0x00d9a441,0.72f);
  }

  /* ==================== 左栏 (x=24..584, w=560) ==================== */
  {
    const float LX=24.0f, LW_T=560.0f, RXE=LX+LW_T;

    /* ---- 1. SYSTEM // KERNEL (y=120..356, h=236) ---- */
    {
      const float py=120.0f, ph=236.0f;
      term_panel(LX,py,LW_T,ph,0x0033ff66,0x0045d9e0);
      text_s(LX+16.0f,py+9.0f,"SYSTEM // KERNEL",0x0045d9e0,0.78f);
      const char*st=safe_mode?"[SAFE MODE]":(sys_online?"[ONLINE]":"[READY]");
      unsigned int sc=safe_mode?0x00e0553c:(sys_online?0x0033ff66:0x0045d9e0);
      float rw=txt_w(st,0.70f);
      text_s(RXE-16.0f-rw,py+10.0f,st,sc,0.70f);
      term_dash(LX+14.0f,RXE-14.0f,py+36.0f);

      int up=(int)up_s;
      rect(LX+14.0f,py+44.0f,LW_T-28.0f,32.0f,0x0007120c,0.92f);
      rect(LX+14.0f,py+44.0f,3.0f,32.0f,0x0045d9e0,0.85f);
      text_s(LX+24.0f,py+50.0f,"KERNEL",0x001a7a38,0.66f);
      text_s(LX+116.0f,py+49.0f,"linux_latte 7.2.0",0x0033ff66,0.70f);
      text_s(LX+366.0f,py+50.0f,"ARCH",0x001a7a38,0.66f);
      text_s(LX+432.0f,py+49.0f,"CHV-x64",0x0045d9e0,0.70f);

      rect(LX+14.0f,py+80.0f,LW_T-28.0f,32.0f,0x00050b08,0.92f);
      rect(LX+14.0f,py+80.0f,3.0f,32.0f,0x0033ff66,0.85f);
      text_s(LX+24.0f,py+86.0f,"UPTIME",0x001a7a38,0.66f);
      snprintf(tb,sizeof tb,"%dd %02dh %02dm",up/86400,(up%86400)/3600,(up%3600)/60);
      text_s(LX+116.0f,py+85.0f,tb,0x0033ff66,0.70f);
      text_s(LX+292.0f,py+86.0f,"WX",0x001a7a38,0.66f);
      term_trunc(wx_city[0]?wx_city:"--",nb,sizeof nb,0.68f,138.0f);
      text_s(LX+334.0f,py+85.0f,nb,wx_city[0]?0x0045d9e0:0x001a7a38,0.68f);
      if(wx_ok && wx_temp>-200.0f) snprintf(tb,sizeof tb,"%.0fC",wx_temp);
      else snprintf(tb,sizeof tb,"--");
      float wtw=txt_w(tb,0.68f);
      text_s(RXE-22.0f-wtw,py+85.0f,tb,wx_ok?0x00d9a441:0x001a7a38,0.68f);

      rect(LX+14.0f,py+116.0f,LW_T-28.0f,32.0f,0x0007120c,0.92f);
      rect(LX+14.0f,py+116.0f,3.0f,32.0f,thermal_warn?0x00e0553c:0x00d9a441,0.85f);
      text_s(LX+24.0f,py+122.0f,"THERM",0x001a7a38,0.66f);
      char ts0[16], ts1[16], ts2[16];
      if(t_soc>=0) snprintf(ts0,sizeof ts0,"%dC",t_soc); else snprintf(ts0,sizeof ts0,"--");
      if(t_pnit>=0) snprintf(ts1,sizeof ts1,"%dC",t_pnit); else snprintf(ts1,sizeof ts1,"--");
      if(t_bat>=0) snprintf(ts2,sizeof ts2,"%dC",t_bat); else snprintf(ts2,sizeof ts2,"--");
      snprintf(tb,sizeof tb,"SOC:%s  PNIT:%s  BAT:%s",ts0,ts1,ts2);
      text_s(LX+116.0f,py+121.0f,tb,thermal_warn?0x00e0553c:0x0033ff66,0.68f);

      /* POWER / BATTERY CELL 卡片 */
      {
        const float bx=LX+14.0f, by=py+156.0f, bw=LW_T-28.0f, bh=68.0f;
        unsigned int pcol=(bat_mode==1)?0x0066ff88:((bat_mode==2)?0x0045d9e0:((soc_pct<=15)?0x00e0553c:0x00d9a441));
        const char*pmode=(bat_mode==1)?"CHG":((bat_mode==2)?"STB":"BAT");
        rect(bx,by,bw,bh,0x0007120c,0.95f);
        rect(bx,by,bw,1.5f,0x001a7a38,0.75f);
        rect(bx,by+bh-1.5f,bw,1.5f,0x001a7a38,0.75f);
        rect(bx,by,4.0f,bh,pcol,1.0f);

        term_led(bx+12.0f,by+12.0f,12.0f,14.0f,pcol,0.92f);
        text_s(bx+30.0f,by+10.0f,pmode,pcol,0.70f);
        snprintf(tb,sizeof tb,"%3d%%",soc_pct);
        text_s(bx+86.0f,by+7.0f,tb,pcol,0.88f);

        if(bat_volt>0.05) snprintf(tb,sizeof tb,"%.2fV  %+.2fW",bat_volt,bat_pwr);
        else snprintf(tb,sizeof tb,"--V  --W");
        text_s(bx+12.0f,by+40.0f,tb,(bat_volt>0.05)?0x0045d9e0:0x001a7a38,0.66f);

        text_s(bx+254.0f,by+10.0f,"COULOMB CELL",0x001a7a38,0.62f);
        term_bar(bx+254.0f,by+34.0f,264.0f,16.0f,20,(float)soc_pct/100.0f);
      }
    }

    /* ---- 2. CPU / LOAD MATRIX (y=368..768, h=400) ---- */
    {
      const float py=368.0f, ph=400.0f;
      term_panel(LX,py,LW_T,ph,0x0033ff66,0x0045d9e0);
      text_s(LX+16.0f,py+9.0f,"CPU / LOAD // MATRIX",0x0045d9e0,0.78f);
      snprintf(tb,sizeof tb,"L %.2f %.2f %.2f",loadv[0],loadv[1],loadv[2]);
      float rw=txt_w(tb,0.68f);
      text_s(RXE-16.0f-rw,py+11.0f,tb,0x0033ff66,0.68f);
      term_dash(LX+14.0f,RXE-14.0f,py+36.0f);

      /* 左侧环形表 + 右侧 loadv[3] 面板 */
      rect(LX+14.0f,py+44.0f,124.0f,92.0f,0x0007120c,0.92f);
      rect(LX+14.0f,py+44.0f,124.0f,1.5f,0x001a7a38,0.65f);
      float acx=LX+76.0f, acy=py+92.0f;
      ring(acx,acy,36.0f,2.5f,0x001a7a38,0.55f);
      ring(acx,acy,30.0f,3.0f,heat(cavg/100.0f),0.90f);
      text_s(LX+22.0f,py+48.0f,"AVG",0x001a7a38,0.58f);
      snprintf(tb,sizeof tb,"%2.0f%%",cavg);
      float aw=txt_w(tb,0.94f);
      text_s(acx-aw*0.5f,acy-14.0f,tb,heat(cavg/100.0f),0.94f);

      static const char*const ltag[3]={"1M LOAD","5M LOAD","15M LOAD"};
      for(int k=0;k<3;k++){
        float lx0=LX+148.0f+(float)k*136.0f, ly0=py+44.0f, lw0=126.0f, lh0=92.0f;
        float lfrac=(float)(loadv[k]/(double)cnt_c);
        if(lfrac>1.0f) lfrac=1.0f;
        rect(lx0,ly0,lw0,lh0,0x0007120c,0.92f);
        rect(lx0,ly0,lw0,1.5f,0x001a7a38,0.65f);
        rect(lx0,ly0+lh0-1.5f,lw0,1.5f,0x001a7a38,0.65f);
        text_s(lx0+10.0f,ly0+8.0f,ltag[k],0x001a7a38,0.58f);
        snprintf(tb,sizeof tb,"%.2f",loadv[k]);
        text_s(lx0+10.0f,ly0+32.0f,tb,heat(lfrac),0.84f);
        term_bar(lx0+10.0f,ly0+66.0f,lw0-20.0f,12.0f,10,lfrac);
      }

      /* 4 核灯管 */
      for(int i=0;i<disp_c;i++){
        float ry=py+144.0f+(float)i*33.0f;
        float pct=(float)cpu_pct[i];
        snprintf(tb,sizeof tb,"C%d",i);
        text_s(LX+16.0f,ry+3.0f,tb,0x001a7a38,0.72f);
        snprintf(tb,sizeof tb,"%5.1f%%",pct);
        text_s(LX+54.0f,ry+3.0f,tb,heat(pct/100.0f),0.72f);
        term_bar(LX+148.0f,ry+6.0f,396.0f,14.0f,24,pct/100.0f);
      }

      /* CPU 实时波形图 */
      term_dots(LX+14.0f,RXE-14.0f,py+278.0f);
      text_s(LX+16.0f,py+286.0f,"CPU WAVEFORM // TRACE",0x001a7a38,0.62f);
      snprintf(tb,sizeof tb,"%02d/%d SAMPLES",hn,HISTN);
      float sw=txt_w(tb,0.62f);
      text_s(RXE-16.0f-sw,py+286.0f,tb,0x0045d9e0,0.62f);
      term_spark(LX+14.0f,py+308.0f,LW_T-28.0f,80.0f,chist,hn,36,9);
    }

    /* ---- 3. MEMORY // RAM & SWAP (y=780..1030, h=250) ---- */
    {
      const float py=780.0f, ph=250.0f;
      term_panel(LX,py,LW_T,ph,0x0045d9e0,0x0033ff66);
      text_s(LX+16.0f,py+9.0f,"MEMORY // ALLOCATION",0x0045d9e0,0.78f);
      if(ram_pct>=0) snprintf(tb,sizeof tb,"RAM %d%%",ram_pct); else snprintf(tb,sizeof tb,"RAM --");
      float rw=txt_w(tb,0.70f);
      text_s(RXE-16.0f-rw,py+10.0f,tb,(ram_pct>=0)?heat((float)ram_pct/100.0f):0x001a7a38,0.70f);
      term_dash(LX+14.0f,RXE-14.0f,py+36.0f);

      /* MEM */
      text_s(LX+16.0f,py+50.0f,"MEM",0x001a7a38,0.72f);
      if(mem_t>0.0) snprintf(tb,sizeof tb,"%5.0f/%5.0f M",mem_u,mem_t);
      else snprintf(tb,sizeof tb,"  -- /  -- M");
      text_s(LX+82.0f,py+50.0f,tb,mem_t>0.0?0x0033ff66:0x001a7a38,0.72f);
      term_bar(LX+266.0f,py+53.0f,278.0f,15.0f,20,(float)(mem_t>0.0?mem_u/mem_t:0.0));

      /* SWAP */
      text_s(LX+16.0f,py+96.0f,"SWAP",0x001a7a38,0.72f);
      if(swp_t>0.0) snprintf(tb,sizeof tb,"%5.0f/%5.0f M",swp_u,swp_t);
      else snprintf(tb,sizeof tb,"  -- /  -- M");
      text_s(LX+82.0f,py+96.0f,tb,swp_t>0.0?0x00d9a441:0x001a7a38,0.72f);
      term_bar(LX+266.0f,py+99.0f,278.0f,15.0f,20,(float)(swp_t>0.0?swp_u/swp_t:0.0));

      /* DISK */
      text_s(LX+16.0f,py+142.0f,"DISK",0x001a7a38,0.72f);
      if(dk_t>0.0) snprintf(tb,sizeof tb,"%5.1f/%5.1f G",dk_u,dk_t);
      else snprintf(tb,sizeof tb,"  -- /  -- G");
      text_s(LX+82.0f,py+142.0f,tb,dk_t>0.0?0x0045d9e0:0x001a7a38,0.72f);
      term_bar(LX+266.0f,py+145.0f,278.0f,15.0f,20,(float)(dk_t>0.0?dk_u/dk_t:0.0));

      term_dots(LX+14.0f,RXE-14.0f,py+182.0f);
      rect(LX+14.0f,py+194.0f,LW_T-28.0f,42.0f,0x0007120c,0.92f);
      rect(LX+14.0f,py+194.0f,3.0f,42.0f,0x0045d9e0,0.85f);
      double mfree=(mem_t>mem_u)?(mem_t-mem_u):0.0;
      double sfree=(swp_t>swp_u)?(swp_t-swp_u):0.0;
      double dfree=(dk_t>dk_u)?(dk_t-dk_u):0.0;
      if(mem_t>0.0) snprintf(tb,sizeof tb,"AVAIL %.0fM  //  SWP-FREE %.0fM  //  ROOT-FREE %.1fG",mfree,sfree,dfree);
      else snprintf(tb,sizeof tb,"MEMORY TELEMETRY --");
      text_s(LX+26.0f,py+205.0f,tb,mem_t>0.0?0x0045d9e0:0x001a7a38,0.64f);
    }

    /* ---- 4. GPU // GEN8 MATRIX (y=1042..1464, h=422) ---- */
    {
      const float py=1042.0f, ph=422.0f;
      term_panel(LX,py,LW_T,ph,0x0033ff66,0x0045d9e0);
      text_s(LX+16.0f,py+9.0f,"GPU // GEN8 MATRIX",0x0045d9e0,0.78f);
      if(gpu_max>0) snprintf(tb,sizeof tb,"%d / %d MHz",gpu_freq,gpu_max);
      else snprintf(tb,sizeof tb,"-- / -- MHz");
      float rw=txt_w(tb,0.70f);
      text_s(RXE-16.0f-rw,py+10.0f,tb,gpu_max>0?0x00d9a441:0x001a7a38,0.70f);
      term_dash(LX+14.0f,RXE-14.0f,py+36.0f);

      text_s(LX+16.0f,py+48.0f,"UTIL",0x001a7a38,0.72f);
      snprintf(tb,sizeof tb,"%3d%%",gpu_util);
      text_s(LX+84.0f,py+47.0f,tb,heat((float)gpu_util/100.0f),0.78f);
      term_bar(LX+158.0f,py+50.0f,386.0f,15.0f,22,(float)gpu_util/100.0f);

      text_s(LX+16.0f,py+86.0f,"CLK",0x001a7a38,0.72f);
      if(gpu_max>0) snprintf(tb,sizeof tb,"%3dM",gpu_freq); else snprintf(tb,sizeof tb," --M");
      text_s(LX+84.0f,py+85.0f,tb,gpu_max>0?0x0045d9e0:0x001a7a38,0.76f);
      term_bar(LX+158.0f,py+88.0f,386.0f,15.0f,22,(gpu_max>0)?((float)gpu_freq/(float)gpu_max):0.0f);

      term_dots(LX+14.0f,RXE-14.0f,py+122.0f);

      /* 左块：4x4 EU Matrix 网格 */
      {
        const float mx0=LX+14.0f, my0=py+132.0f, mw0=176.0f, mh0=240.0f;
        rect(mx0,my0,mw0,mh0,0x0007120c,0.92f);
        rect(mx0,my0,mw0,1.5f,0x001a7a38,0.65f);
        rect(mx0,my0+mh0-1.5f,mw0,1.5f,0x001a7a38,0.65f);
        text_s(mx0+10.0f,my0+8.0f,"EU-16 MATRIX",0x001a7a38,0.60f);

        int lit=(gpu_util*16+50)/100;
        if(gpu_util>0 && lit<1) lit=1;
        if(lit>16) lit=16;
        for(int r=0;r<4;r++){
          for(int c=0;c<4;c++){
            int idx=r*4+c;
            float tx0=mx0+12.0f+(float)c*39.0f;
            float ty0=my0+36.0f+(float)r*42.0f;
            int on=(idx<lit);
            unsigned int cc=on?heat((float)(idx+1)/16.0f):0x000b1d13;
            rect(tx0,ty0,33.0f,35.0f,cc,on?0.92f:0.85f);
            if(on) rect(tx0+6.0f,ty0+6.0f,21.0f,6.0f,0x00e6fff0,0.32f);
          }
        }
        text_s(mx0+10.0f,my0+212.0f,gpu_max>0?"RC6 ACTIVE":"OFFLINE",gpu_max>0?0x0033ff66:0x00e0553c,0.58f);
      }

      /* 右块：GPU 波形历史 */
      {
        const float gx0=LX+202.0f, gy0=py+132.0f, gw0=344.0f, gh0=240.0f;
        rect(gx0,gy0,gw0,gh0,0x0007120c,0.92f);
        rect(gx0,gy0,gw0,1.5f,0x001a7a38,0.65f);
        rect(gx0,gy0+gh0-1.5f,gw0,1.5f,0x001a7a38,0.65f);

        double gpeak=0.0;
        for(int i=0;i<gn;i++) if(ghist[i]>gpeak) gpeak=ghist[i];
        text_s(gx0+10.0f,gy0+8.0f,"GPU TRACE",0x001a7a38,0.60f);
        snprintf(tb,sizeof tb,"PK %.0f%%",gpeak);
        float pkw=txt_w(tb,0.60f);
        text_s(gx0+gw0-10.0f-pkw,gy0+8.0f,tb,0x0045d9e0,0.60f);
        term_spark(gx0+8.0f,gy0+34.0f,gw0-16.0f,196.0f,ghist,gn,26,16);
      }

      text_s(LX+16.0f,py+384.0f,"DRM/KMS: /sys/class/drm/card0  //  RENDER: GLES2",0x001a7a38,0.60f);
    }
  }

  /* ==================== 中栏 (x=596..1176, w=580) ==================== */
  {
    const float MX=596.0f, MW_T=580.0f, MXE=MX+MW_T;

    /* ---- 1. PROCESS TOP (y=120..446, h=326) ---- */
    {
      const float py=120.0f, ph=326.0f;
      term_panel(MX,py,MW_T,ph,0x0045d9e0,0x0033ff66);
      text_s(MX+16.0f,py+9.0f,"PROCESS TOP // SCHEDULER",0x0045d9e0,0.78f);
      if(tn>0) snprintf(tb,sizeof tb,"TOP %02d",tn); else snprintf(tb,sizeof tb,"[NO DATA]");
      float rw=txt_w(tb,0.70f);
      text_s(MXE-16.0f-rw,py+10.0f,tb,tn>0?0x00d9a441:0x001a7a38,0.70f);
      term_dash(MX+14.0f,MXE-14.0f,py+36.0f);

      text_s(MX+18.0f,py+45.0f,"#",0x001a7a38,0.62f);
      text_s(MX+52.0f,py+45.0f,"PROCESS",0x001a7a38,0.62f);
      text_s(MX+256.0f,py+45.0f,"CPU%",0x001a7a38,0.62f);
      text_s(MX+336.0f,py+45.0f,"LOAD",0x001a7a38,0.62f);
      float mrw=txt_w("RSS",0.62f);
      text_s(MXE-18.0f-mrw,py+45.0f,"RSS",0x001a7a38,0.62f);

      if(tn<=0){
        rect(MX+14.0f,py+76.0f,MW_T-28.0f,232.0f,0x0007120c,0.92f);
        text_s(MX+156.0f,py+176.0f,"NO PROCESS TELEMETRY // --",0x001a7a38,0.72f);
      } else {
        for(int i=0;i<tn && i<6;i++){
          float ry=py+72.0f+(float)i*40.0f;
          rect(MX+14.0f,ry,MW_T-28.0f,34.0f,(i%2)?0x0007120c:0x00050b08,0.92f);
          snprintf(tb,sizeof tb,"%02d",i+1);
          text_s(MX+18.0f,ry+7.0f,tb,0x001a7a38,0.68f);

          term_trunc(tc[i],nb,sizeof nb,0.70f,190.0f);
          text_s(MX+52.0f,ry+6.0f,nb,0x0033ff66,0.70f);

          snprintf(tb,sizeof tb,"%5.1f%%",tcpu[i]);
          text_s(MX+252.0f,ry+6.0f,tb,heat(tcpu[i]/100.0f),0.70f);

          term_bar(MX+336.0f,ry+10.0f,140.0f,13.0f,10,tcpu[i]/100.0f);

          snprintf(tb,sizeof tb,"%4dM",tmem[i]);
          float mw=txt_w(tb,0.70f);
          text_s(MXE-18.0f-mw,ry+6.0f,tb,0x0045d9e0,0.70f);
        }
      }
    }

    /* ---- 2. SERVICES // NODES & DAEMONS (y=458..856, h=398) ---- */
    {
      const float py=458.0f, ph=398.0f;
      term_panel(MX,py,MW_T,ph,0x0033ff66,0x0045d9e0);
      text_s(MX+16.0f,py+9.0f,"SERVICES // NODES & DAEMONS",0x0045d9e0,0.78f);
      snprintf(tb,sizeof tb,"NODES %d/%d",nodes_up,NAS_N);
      float rw=txt_w(tb,0.68f);
      text_s(MXE-16.0f-rw,py+10.0f,tb,(nodes_up==NAS_N)?0x0033ff66:((nodes_up>0)?0x00d9a441:0x00e0553c),0.68f);
      term_dash(MX+14.0f,MXE-14.0f,py+36.0f);

      for(int i=0;i<NAS_N;i++){
        float cx=MX+14.0f, cy=py+44.0f+(float)i*58.0f, cw=MW_T-28.0f, ch=52.0f;
        int up=s_snap[i].up, rtt=s_snap[i].rtt, hs=s_snap[i].have_stat, mp=s_snap[i].mempct;
        double ld=s_snap[i].load;
        unsigned int sc=up?0x0033ff66:(hs?0x00d9a441:0x00e0553c);

        rect(cx,cy,cw,ch,up?0x0007120c:0x00100a08,0.94f);
        rect(cx,cy,cw,1.5f,0x001a7a38,0.55f);
        rect(cx,cy,4.0f,ch,sc,1.0f);
        term_led(cx+12.0f,cy+19.0f,10.0f,14.0f,sc,up?(0.65f+0.35f*pulse):0.90f);

        text_s(cx+30.0f,cy+5.0f,s_snap[i].name,0x0033ff66,0.72f);
        text_s(cx+30.0f,cy+29.0f,s_snap[i].ip,0x001a7a38,0.54f);

        if(up) snprintf(tb,sizeof tb,"%4dms",rtt); else snprintf(tb,sizeof tb,"OFFLINE");
        text_s(cx+168.0f,cy+15.0f,tb,sc,0.66f);

        if(hs && ld>=0.0) snprintf(tb,sizeof tb,"L%.2f",ld); else snprintf(tb,sizeof tb,"L --");
        text_s(cx+260.0f,cy+15.0f,tb,hs?0x0045d9e0:0x001a7a38,0.66f);

        if(hs && mp>=0) snprintf(tb,sizeof tb,"%3d%%",mp); else snprintf(tb,sizeof tb," --");
        text_s(cx+332.0f,cy+15.0f,tb,(hs&&mp>=0)?heat((float)mp/100.0f):0x001a7a38,0.66f);
        term_bar(cx+388.0f,cy+19.0f,66.0f,12.0f,6,(hs&&mp>=0)?((float)mp/100.0f):0.0f);

        const char*stag=up?"ONLINE":(hs?"WARN":"OFFLINE");
        float stw=txt_w(stag,0.58f);
        text_s(cx+cw-10.0f-stw,cy+16.0f,stag,sc,0.58f);
      }

      term_dots(MX+14.0f,MXE-14.0f,py+280.0f);
      text_s(MX+16.0f,py+289.0f,"LOCAL SYSTEMD // UNITS",0x001a7a38,0.62f);
      snprintf(tb,sizeof tb,"%d/6 ACTIVE",svc_up);
      float uw=txt_w(tb,0.62f);
      text_s(MXE-16.0f-uw,py+289.0f,tb,(svc_up==6)?0x0033ff66:0x00d9a441,0.62f);

      static const char*const s_short[6]={"ssh","logind","udevd","gpu-dash","journal","network"};
      for(int i=0;i<6;i++){
        int ci=i%3, ri=i/3;
        float px0=MX+14.0f+(float)ci*186.0f, py0=py+314.0f+(float)ri*38.0f;
        float pw0=178.0f, ph0=32.0f;
        int on=svc_on[i];
        unsigned int uc=on?0x0033ff66:0x00e0553c;
        rect(px0,py0,pw0,ph0,on?0x0007160d:0x00160807,0.94f);
        rect(px0,py0,3.0f,ph0,uc,1.0f);
        term_led(px0+9.0f,py0+10.0f,8.0f,12.0f,uc,on?0.92f:0.80f);
        text_s(px0+23.0f,py0+6.0f,s_short[i],on?0x0033ff66:0x00e0553c,0.62f);
        text_s(px0+pw0-42.0f,py0+7.0f,on?"RUN":"OFF",uc,0.58f);
      }
    }

    /* ---- 3. NETWORK / WIFI // RF LINK (y=868..1168, h=300) ---- */
    {
      const float py=868.0f, ph=300.0f;
      term_panel(MX,py,MW_T,ph,0x0045d9e0,0x0033ff66);
      text_s(MX+16.0f,py+9.0f,"NETWORK / WIFI // RF LINK",0x0045d9e0,0.78f);
      const char*wst=has_wifi?"[CONNECTED]":"[OFFLINE]";
      float rw=txt_w(wst,0.68f);
      text_s(MXE-16.0f-rw,py+10.0f,wst,has_wifi?0x0033ff66:0x00e0553c,0.68f);
      term_dash(MX+14.0f,MXE-14.0f,py+36.0f);

      /* 当前 WiFi 摘要框 */
      {
        const float wx0=MX+14.0f, wy0=py+44.0f, ww0=MW_T-28.0f, wh0=76.0f;
        rect(wx0,wy0,ww0,wh0,0x0007120c,0.94f);
        rect(wx0,wy0,ww0,1.5f,0x001a7a38,0.65f);
        rect(wx0,wy0,4.0f,wh0,has_wifi?0x0033ff66:0x00e0553c,1.0f);

        text_s(wx0+12.0f,wy0+8.0f,"SSID",0x001a7a38,0.64f);
        term_trunc(has_wifi?wifi_cur:"OFFLINE",nb,sizeof nb,0.72f,210.0f);
        text_s(wx0+72.0f,wy0+6.0f,nb,has_wifi?0x0033ff66:0x00e0553c,0.72f);

        if(has_wifi) snprintf(tb,sizeof tb,"%d dBm",wifi_cur_sig); else snprintf(tb,sizeof tb,"-- dBm");
        text_s(wx0+308.0f,wy0+7.0f,tb,has_wifi?0x0045d9e0:0x001a7a38,0.68f);
        int bars=has_wifi?((wifi_cur_sig>=-55)?4:((wifi_cur_sig>=-65)?3:((wifi_cur_sig>=-75)?2:1))):0;
        for(int b=0;b<4;b++){
          float bh=6.0f+(float)b*4.5f;
          rect(wx0+472.0f+(float)b*12.0f,wy0+28.0f-bh,8.0f,bh,(b<bars)?0x0033ff66:0x000b1d13,1.0f);
        }

        text_s(wx0+12.0f,wy0+42.0f,"IP",0x001a7a38,0.64f);
        text_s(wx0+72.0f,wy0+41.0f,wifi_ip[0]?wifi_ip:"--",wifi_ip[0]?0x0045d9e0:0x001a7a38,0.66f);
        snprintf(tb,sizeof tb,"RX %.2fM  TX %.2fM",rxr,txr);
        float rtw=txt_w(tb,0.64f);
        text_s(wx0+ww0-12.0f-rtw,wy0+42.0f,tb,0x0033ff66,0.64f);
      }

      text_s(MX+16.0f,py+129.0f,"SCAN LIST // wifi_ssid[]",0x001a7a38,0.62f);
      snprintf(tb,sizeof tb,"%d APs",wifi_cnt);
      float acw=txt_w(tb,0.62f);
      text_s(MXE-16.0f-acw,py+129.0f,tb,0x0045d9e0,0.62f);

      if(wifi_cnt<=0){
        rect(MX+14.0f,py+156.0f,MW_T-28.0f,128.0f,0x0007120c,0.92f);
        text_s(MX+170.0f,py+208.0f,"NO AP SCAN RESULTS // --",0x001a7a38,0.70f);
      } else {
        for(int i=0;i<wifi_cnt && i<4;i++){
          float ry=py+154.0f+(float)i*33.0f;
          int is_cur=(has_wifi && strcmp(wifi_ssid[i],wifi_cur)==0);
          rect(MX+14.0f,ry,MW_T-28.0f,28.0f,is_cur?0x000a2015:0x00050b08,0.94f);
          if(is_cur) rect(MX+14.0f,ry,3.0f,28.0f,0x0033ff66,1.0f);

          text_s(MX+24.0f,ry+4.0f,is_cur?"*":".",is_cur?0x0033ff66:0x001a7a38,0.66f);
          term_trunc(wifi_ssid[i],nb,sizeof nb,0.66f,228.0f);
          text_s(MX+42.0f,ry+4.0f,nb,is_cur?0x00e6fff0:0x0033ff66,0.66f);
          text_s(MX+292.0f,ry+5.0f,wifi_sec[i]?"WPA":"OPEN",wifi_sec[i]?0x00d9a441:0x0045d9e0,0.60f);

          snprintf(tb,sizeof tb,"%4ddBm",wifi_sig[i]);
          text_s(MX+364.0f,ry+5.0f,tb,0x0045d9e0,0.62f);
          float sfr=(float)(wifi_sig[i]+95)/50.0f;
          term_bar(MX+468.0f,ry+8.0f,86.0f,11.0f,8,sfr);
        }
      }
    }

    /* ---- 4. PUBLIC RELEASE CAPABILITIES ---- */
    {
      const float py=1180.0f, ph=284.0f;
      term_panel(MX,py,MW_T,ph,0x0033ff66,0x0045d9e0);
      text_s(MX+16.0f,py+9.0f,"LOCAL-ONLY CAPABILITIES",0x0045d9e0,0.78f);
      term_dash(MX+14.0f,MXE-14.0f,py+36.0f);
      text_s(MX+20.0f,py+80.0f,"Online media: unavailable",0x0045d9e0,0.76f);
      text_s(MX+20.0f,py+130.0f,"Account login: unavailable",0x0045d9e0,0.76f);
      text_s(MX+20.0f,py+180.0f,"Remote monitoring: unavailable",0x0045d9e0,0.76f);
    }
  }

  /* ==================== 右栏 (x=1188..1728, w=540) ==================== */
  {
    const float RX=1188.0f, RW_T=540.0f, RXE=RX+RW_T;

    /* ---- 1. CONSOLE // READ-ONLY DATA (y=120..438, h=318) ---- */
    {
      const float py=120.0f, ph=318.0f;
      term_panel(RX,py,RW_T,ph,0x0033ff66,0x0045d9e0);
      text_s(RX+16.0f,py+9.0f,"CONSOLE // READ-ONLY DATA",0x0045d9e0,0.78f);
      float rw=txt_w("[READ-ONLY]",0.66f);
      text_s(RXE-16.0f-rw,py+10.0f,"[READ-ONLY]",0x001a7a38,0.66f);
      term_dash(RX+14.0f,RXE-14.0f,py+36.0f);

      const float cx=RX+14.0f, cy=py+46.0f, cw=RW_T-28.0f, ch=258.0f;
      rect(cx,cy,cw,ch,0x00030705,0.97f);
      rect(cx,cy,cw,1.5f,0x001a7a38,0.75f);
      rect(cx,cy+ch-1.5f,cw,1.5f,0x001a7a38,0.75f);

      int up=(int)up_s;
      text_s(cx+10.0f,cy+8.0f,"$ uname -sr && uptime",0x0045d9e0,0.62f);
      snprintf(tb,sizeof tb,"linux_latte 7.2.0  //  up %dd %02dh%02dm",up/86400,(up%86400)/3600,(up%3600)/60);
      text_s(cx+22.0f,cy+30.0f,tb,0x0033ff66,0.64f);

      text_s(cx+10.0f,cy+58.0f,"$ sysctl --load --mem",0x0045d9e0,0.62f);
      if(mem_t>0.0) snprintf(tb,sizeof tb,"load %.2f/%.2f/%.2f  mem %.0f/%.0fM",loadv[0],loadv[1],loadv[2],mem_u,mem_t);
      else snprintf(tb,sizeof tb,"load %.2f/%.2f/%.2f  mem --/--M",loadv[0],loadv[1],loadv[2]);
      text_s(cx+22.0f,cy+80.0f,tb,0x0033ff66,0.64f);

      text_s(cx+10.0f,cy+108.0f,"$ drm-stat --gpu --net",0x0045d9e0,0.62f);
      if(gpu_max>0) snprintf(tb,sizeof tb,"gpu %d%% @ %d/%dMHz  wifi:%s",gpu_util,gpu_freq,gpu_max,has_wifi?wifi_cur:"OFFLINE");
      else snprintf(tb,sizeof tb,"gpu -- @ --/--MHz  wifi:%s",has_wifi?wifi_cur:"OFFLINE");
      term_trunc(tb,nb,sizeof nb,0.64f,cw-32.0f);
      text_s(cx+22.0f,cy+130.0f,nb,0x0033ff66,0.64f);

      text_s(cx+10.0f,cy+158.0f,"$ av-pipe --wx --svc",0x0045d9e0,0.62f);
      snprintf(tb,sizeof tb,"wx:%s  aud:%s  vid:%s  nodes:%d/%d",
               wx_city[0]?wx_city:"--",
               media_active?(media_active?"PAUSE":"PLAY"):"IDLE",
               media_active?"PLAY":"IDLE",nodes_up,NAS_N);
      term_trunc(tb,nb,sizeof nb,0.64f,cw-32.0f);
      text_s(cx+22.0f,cy+180.0f,nb,0x00d9a441,0.64f);

      term_dots(cx+10.0f,cx+cw-10.0f,cy+212.0f);
      text_s(cx+10.0f,cy+224.0f,"device: diagnostics",0x0033ff66,0.68f);
      text_s(cx+158.0f,cy+224.0f,"watch -n1 telemetry",0x0045d9e0,0.66f);
      if(blink) rect(cx+362.0f,cy+225.0f,11.0f,18.0f,0x0033ff66,0.95f);
    }

    /* ---- 2. EVENT LOG // LIVE TELEMETRY (y=450..978, h=528) ---- */
    {
      const float py=450.0f, ph=528.0f;
      term_panel(RX,py,RW_T,ph,0x0045d9e0,0x0033ff66);
      text_s(RX+16.0f,py+9.0f,"EVENT LOG // DIAGNOSTIC",0x0045d9e0,0.78f);
      float rw=txt_w("[LIVE AUDIT]",0.66f);
      text_s(RXE-16.0f-rw,py+10.0f,"[LIVE AUDIT]",0x0033ff66,0.66f);
      term_dash(RX+14.0f,RXE-14.0f,py+36.0f);

      char tstamp[12];
      snprintf(tstamp,sizeof tstamp,"%02d:%02d:%02d",tm_now->tm_hour,tm_now->tm_min,tm_now->tm_sec);

      const char*tags[9];
      unsigned int tcols[9];
      char msgs[9][160];

      /* 0: CPU/LOAD */
      tags[0]=(cavg>=85.0f||loadv[0]>(double)cnt_c*1.5)?"[WARN]":"[OK]";
      tcols[0]=(cavg>=85.0f||loadv[0]>(double)cnt_c*1.5)?0x00d9a441:0x0033ff66;
      snprintf(msgs[0],sizeof msgs[0],"CPU %.0f%%  LOAD %.2f/%.2f/%.2f",cavg,loadv[0],loadv[1],loadv[2]);

      /* 1: MEM/SWAP */
      tags[1]=(ram_pct>=90)?"[ERR]":((ram_pct>=75)?"[WARN]":"[OK]");
      tcols[1]=(ram_pct>=90)?0x00e0553c:((ram_pct>=75)?0x00d9a441:0x0033ff66);
      if(mem_t>0.0) snprintf(msgs[1],sizeof msgs[1],"RAM %.0f/%.0fM (%d%%) SWP %d%%",mem_u,mem_t,ram_pct,(swp_pct>=0)?swp_pct:0);
      else snprintf(msgs[1],sizeof msgs[1],"RAM --/--M  SWAP --");

      /* 2: GPU */
      tags[2]=(gpu_max<=0)?"[WARN]":((gpu_util>=85)?"[WARN]":"[OK]");
      tcols[2]=(gpu_max<=0||gpu_util>=85)?0x00d9a441:0x0033ff66;
      if(gpu_max>0) snprintf(msgs[2],sizeof msgs[2],"GPU %d%% @ %d/%d MHz",gpu_util,gpu_freq,gpu_max);
      else snprintf(msgs[2],sizeof msgs[2],"GPU TELEMETRY OFFLINE");

      /* 3: THERMAL */
      tags[3]=(t_soc>=78)?"[ERR]":((t_soc>=65)?"[WARN]":"[OK]");
      tcols[3]=(t_soc>=78)?0x00e0553c:((t_soc>=65)?0x00d9a441:0x0033ff66);
      if(t_soc>=0 || t_pnit>=0 || t_bat>=0){
        char e0[16], e1[16], e2[16];
        if(t_soc>=0) snprintf(e0,sizeof e0,"%dC",t_soc); else snprintf(e0,sizeof e0,"--");
        if(t_pnit>=0) snprintf(e1,sizeof e1,"%dC",t_pnit); else snprintf(e1,sizeof e1,"--");
        if(t_bat>=0) snprintf(e2,sizeof e2,"%dC",t_bat); else snprintf(e2,sizeof e2,"--");
        snprintf(msgs[3],sizeof msgs[3],"THERM SOC %s  PNIT %s  BAT %s",e0,e1,e2);
      } else {
        snprintf(msgs[3],sizeof msgs[3],"THERMAL SENSORS --");
      }

      /* 4: POWER */
      tags[4]=power_crit?"[ERR]":((soc_pct<=20&&!chg_online)?"[WARN]":"[OK]");
      tcols[4]=power_crit?0x00e0553c:((soc_pct<=20&&!chg_online)?0x00d9a441:0x0033ff66);
      if(bat_volt>0.05) snprintf(msgs[4],sizeof msgs[4],"PWR %d%%  %.2fV  %s",soc_pct,bat_volt,(bat_mode==1)?"CHARGING":((bat_mode==2)?"AC-STB":"BATTERY"));
      else snprintf(msgs[4],sizeof msgs[4],"PWR %d%%  --V",soc_pct);

      /* 5: WIFI */
      tags[5]=has_wifi?"[OK]":"[ERR]";
      tcols[5]=has_wifi?0x0033ff66:0x00e0553c;
      if(has_wifi) snprintf(msgs[5],sizeof msgs[5],"WLAN %s (%ddBm) AP:%d",wifi_cur,wifi_cur_sig,wifi_cnt);
      else snprintf(msgs[5],sizeof msgs[5],"WLAN OFFLINE  AP:%d",wifi_cnt);

      /* 6: WX */
      tags[6]=wx_ok?"[INFO]":"[WARN]";
      tcols[6]=wx_ok?0x0045d9e0:0x00d9a441;
      if(wx_city[0]) snprintf(msgs[6],sizeof msgs[6],"WX %s  %s",wx_city,wx_ok?(wx_desc[0]?wx_desc:"OK"):"OFFLINE");
      else snprintf(msgs[6],sizeof msgs[6],"WX CITY --  OFFLINE");

      /* 7: SERVICES & TOP */
      tags[7]=(nodes_up==NAS_N && svc_up==6)?"[OK]":((nodes_up>0||svc_up>=4)?"[WARN]":"[ERR]");
      tcols[7]=(nodes_up==NAS_N && svc_up==6)?0x0033ff66:((nodes_up>0||svc_up>=4)?0x00d9a441:0x00e0553c);
      snprintf(msgs[7],sizeof msgs[7],"SRV %d/%d UP  UNITS %d/6 ACTIVE",nodes_up,NAS_N,svc_up);

      /* 8: TOP & MEDIA */
      tags[8]=(media_active)?"[INFO]":"[OK]";
      tcols[8]=(media_active)?0x0045d9e0:0x0033ff66;
      if(tn>0) snprintf(msgs[8],sizeof msgs[8],"TOP:%.24s(%.0f%%)  A:%s V:%s",tc[0][0]?tc[0]:"--",tcpu[0],media_active?"ON":"--",media_active?"ON":"--");
      else snprintf(msgs[8],sizeof msgs[8],"TOP:--  AUD:%s  VID:%s",media_active?"ON":"OFF",media_active?"ON":"OFF");

      for(int k=0;k<9;k++){
        float ry=py+46.0f+(float)k*52.0f, rh=45.0f;
        rect(RX+14.0f,ry,RW_T-28.0f,rh,(k%2)?0x0007120c:0x00050b08,0.94f);
        rect(RX+14.0f,ry,3.0f,rh,tcols[k],0.95f);
        text_s(RX+24.0f,ry+12.0f,tstamp,0x001a7a38,0.58f);
        text_s(RX+100.0f,ry+11.0f,tags[k],tcols[k],0.60f);
        term_trunc(msgs[k],nb,sizeof nb,0.64f,340.0f);
        text_s(RX+174.0f,ry+10.0f,nb,0x00e6fff0,0.64f);
      }
    }

    /* ---- 3. DIAGNOSTIC SUMMARY & STATUS BAY (y=990..1464, h=474) ---- */
    {
      const float py=990.0f, ph=474.0f;
      term_panel(RX,py,RW_T,ph,0x0033ff66,0x0045d9e0);
      text_s(RX+16.0f,py+9.0f,"DIAGNOSTIC SUMMARY // HEALTH",0x0045d9e0,0.78f);
      snprintf(tb,sizeof tb,"HEALTH %d%%",hscore);
      float rw=txt_w(tb,0.70f);
      text_s(RXE-16.0f-rw,py+10.0f,tb,(hscore>=80)?0x0033ff66:((hscore>=55)?0x00d9a441:0x00e0553c),0.70f);
      term_dash(RX+14.0f,RXE-14.0f,py+36.0f);

      /* 6 个子系统信号牌 (2x3) */
      const char*s_lbl[6]={"COMPUTE","MEMORY","GRAPHICS","PWR/THM","NETWORK","A/V PIPE"};
      const char*s_st[6];
      char s_sub[6][48];
      unsigned int s_col[6];

      s_st[0]=(cavg>=85.0f)?"WARN":"OK";
      s_col[0]=(cavg>=85.0f)?0x00d9a441:0x0033ff66;
      snprintf(s_sub[0],sizeof s_sub[0],"%2.0f%%  L%.2f",cavg,loadv[0]);

      s_st[1]=(ram_pct<0)?"--":((ram_pct>=90)?"CRIT":((ram_pct>=75)?"WARN":"OK"));
      s_col[1]=(ram_pct<0)?0x001a7a38:((ram_pct>=90)?0x00e0553c:((ram_pct>=75)?0x00d9a441:0x0033ff66));
      snprintf(s_sub[1],sizeof s_sub[1],"R %d%% S %d%%",(ram_pct>=0)?ram_pct:0,(swp_pct>=0)?swp_pct:0);

      s_st[2]=(gpu_max<=0)?"OFF":((gpu_util>=85)?"WARN":"OK");
      s_col[2]=(gpu_max<=0)?0x00e0553c:((gpu_util>=85)?0x00d9a441:0x0033ff66);
      snprintf(s_sub[2],sizeof s_sub[2],"%d%% %dMHz",gpu_util,gpu_freq);

      s_st[3]=safe_mode?"WARN":((thermal_warn||soc_pct<=20)?"WARN":"OK");
      s_col[3]=(t_soc>=78||power_crit)?0x00e0553c:((thermal_warn||soc_pct<=20)?0x00d9a441:0x0033ff66);
      snprintf(s_sub[3],sizeof s_sub[3],"%d%%  %dC",soc_pct,(t_soc>=0)?t_soc:0);

      s_st[4]=has_wifi?((nodes_up>0)?"ONLINE":"LOCAL"):"OFFLINE";
      s_col[4]=has_wifi?((nodes_up>0)?0x0033ff66:0x0045d9e0):0x00e0553c;
      snprintf(s_sub[4],sizeof s_sub[4],"N:%d/%d DSK:%d%%",nodes_up,NAS_N,(dsk_pct>=0)?dsk_pct:0);

      s_st[5]=(media_active)?"ACTIVE":"READY";
      s_col[5]=(media_active)?0x0033ff66:0x0045d9e0;
      snprintf(s_sub[5],sizeof s_sub[5],"A:%s V:%s",media_active?"ON":"--",media_active?"ON":"--");

      for(int i=0;i<6;i++){
        int ci=i%2, ri=i/2;
        float tx0=RX+14.0f+(float)ci*260.0f, ty0=py+46.0f+(float)ri*80.0f;
        float tw0=252.0f, th0=72.0f;
        rect(tx0,ty0,tw0,th0,0x0007120c,0.94f);
        rect(tx0,ty0,tw0,1.5f,0x001a7a38,0.65f);
        rect(tx0,ty0,4.0f,th0,s_col[i],1.0f);
        term_led(tx0+12.0f,ty0+12.0f,10.0f,12.0f,s_col[i],0.92f);
        text_s(tx0+28.0f,ty0+9.0f,s_lbl[i],0x001a7a38,0.62f);
        float stw=txt_w(s_st[i],0.62f);
        text_s(tx0+tw0-10.0f-stw,ty0+9.0f,s_st[i],s_col[i],0.62f);
        text_s(tx0+14.0f,ty0+38.0f,s_sub[i],0x00e6fff0,0.70f);
      }

      term_dots(RX+14.0f,RXE-14.0f,py+294.0f);

      /* 综合健康摘要条 */
      const char*verdict=safe_mode?"SAFE MODE: CHECK THERMAL / POWER / DAEMONS":
                         (sys_online?"SYSTEM ONLINE: ALL BUSES NOMINAL":"SYSTEM READY: LOCAL TELEMETRY NOMINAL");
      text_s(RX+16.0f,py+306.0f,verdict,safe_mode?0x00e0553c:(sys_online?0x0033ff66:0x0045d9e0),0.66f);
      term_bar(RX+16.0f,py+338.0f,RW_T-32.0f,18.0f,26,(float)hscore/100.0f);

      /* 底部 READY / SAFE MODE / ONLINE 状态灯组 */
      {
        const char*mlbl[3]={"READY","SAFE MODE","ONLINE"};
        int mact[3]={sys_ready, safe_mode, sys_online};
        unsigned int mcol[3]={0x0045d9e0, 0x00e0553c, 0x0033ff66};
        for(int k=0;k<3;k++){
          float mx0=RX+14.0f+(float)k*174.0f, my0=py+382.0f, mw0=164.0f, mh0=74.0f;
          int on=mact[k];
          unsigned int cc=on?mcol[k]:0x00143824;
          rect(mx0,my0,mw0,mh0,on?0x000b2217:0x00040906,0.96f);
          rect(mx0,my0,mw0,2.0f,cc,on?0.95f:0.55f);
          rect(mx0,my0+mh0-2.0f,mw0,2.0f,cc,on?0.95f:0.55f);
          rect(mx0,my0,2.0f,mh0,cc,on?0.95f:0.55f);
          rect(mx0+mw0-2.0f,my0,2.0f,mh0,cc,on?0.95f:0.55f);
          term_led(mx0+14.0f,my0+28.0f,14.0f,18.0f,on?mcol[k]:0x000b1d13,on?(0.60f+0.40f*pulse):0.85f);
          float lw_m=txt_w(mlbl[k],0.68f);
          text_s(mx0+32.0f+(mw0-40.0f-lw_m)*0.5f,my0+24.0f,mlbl[k],on?0x00e6fff0:0x001a7a38,0.68f);
        }
      }
    }
  }
}

static void draw_scene(float dt){
  if(nv==0&&dt>0) {}

  /* 面板底色（遮住背景） */
  rect(24,58,600,1420,0x00080c08,1.0f);          /* 左栏 */
  rect(632,58,404,1420,0x00080c08,1.0f);         /* 中栏 */
  rect(1040,58,700,1420,0x00080c08,1.0f);        /* 右栏 */
  rect(0,0,LW,62,0x00040806,1.0f);               /* 顶栏 */
  rect(0,LH-66,LW,66,0x00040806,1.0f);           /* 底栏 */
  rect(1738,58,LW-1738,1412,0x00040806,1.0f);    /* 频谱区 */

  /* ---------- 右侧拾音条：CRT 14 通道专业频谱仪 (x=1738..2048, y=58..1478) ---------- */
  {
    float sp_pulse=0.5f+0.5f*sinf((float)(nowms()%62831L)*0.005f);
    float pk_max=0.0f;
    for(int b=0;b<NBAR;b++) if(bar_peak[b]>pk_max) pk_max=bar_peak[b];

    /* CRT 扫描线纹理 */
    for(float sy=66.0f;sy<1466.0f;sy+=14.0f){
      rect(1740.0f,sy,304.0f,2.0f,0x0008160f,0.36f);
    }

    /* 频谱区顶遥测条 (y=68..112) */
    {
      const float sx0=1740.0f, sw0=304.0f;
      rect(sx0,68.0f,sw0,44.0f,0x0007120c,0.95f);
      rect(sx0,68.0f,sw0,2.0f,0x001a7a38,0.9f);
      rect(sx0,110.0f,sw0,2.0f,0x0045d9e0,0.65f);
      rect(sx0,68.0f,14.0f,4.0f,0x0045d9e0,1.0f); rect(sx0,68.0f,4.0f,16.0f,0x0045d9e0,1.0f);
      rect(sx0+sw0-14.0f,68.0f,14.0f,4.0f,0x0045d9e0,1.0f); rect(sx0+sw0-4.0f,68.0f,4.0f,16.0f,0x0045d9e0,1.0f);

      float la=0.55f+0.45f*sp_pulse;
      unsigned int lc=(pk_max>0.82f)?0x00e0553c:0x0033ff66;
      rect(sx0+12.0f,81.0f,12.0f,16.0f,lc,la);
      rect(sx0+14.5f,84.0f,7.0f,10.0f,0x00e6fff0,la*0.55f);
      text_s(sx0+32.0f,79.0f,"AUDIO // 14-CH",0x0045d9e0,0.72f);

      char db_tag[16];
      int pk_db=(int)(-35.0f+pk_max*35.0f+0.5f);
      if(pk_db>0) pk_db=0;
      snprintf(db_tag,sizeof db_tag,"%+3ddB",pk_db);
      float dw=txt_w(db_tag,0.66f);
      text_s(sx0+sw0-10.0f-dw,81.0f,db_tag,(pk_max>0.82f)?0x00e0553c:0x0033ff66,0.66f);
    }

    /* 主频谱面板框 (x=1740..2044, y=118..1466) */
    {
      const float px=1740.0f, py=118.0f, pw=304.0f, ph=1348.0f;
      rect(px,py,pw,ph,0x00050b08,0.92f);
      rect(px,py,pw,2.0f,0x001a7a38,0.85f);
      rect(px,py+ph-2.0f,pw,2.0f,0x001a7a38,0.85f);
      rect(px,py,2.0f,ph,0x001a7a38,0.85f);
      rect(px+pw-2.0f,py,2.0f,ph,0x0045d9e0,0.65f);
      rect(px+4.0f,py+4.0f,pw-8.0f,1.0f,0x001a7a38,0.35f);
      rect(px+4.0f,py+ph-5.0f,pw-8.0f,1.0f,0x001a7a38,0.35f);
      rect(px+4.0f,py+4.0f,1.0f,ph-8.0f,0x001a7a38,0.35f);
      rect(px+pw-5.0f,py+4.0f,1.0f,ph-8.0f,0x0045d9e0,0.28f);
      rect(px,py,18.0f,3.5f,0x0033ff66,0.95f); rect(px,py,3.5f,18.0f,0x0033ff66,0.95f);
      rect(px+pw-18.0f,py,18.0f,3.5f,0x0045d9e0,0.95f); rect(px+pw-3.5f,py,3.5f,18.0f,0x0045d9e0,0.95f);
      rect(px,py+ph-3.5f,18.0f,3.5f,0x0045d9e0,0.95f); rect(px,py+ph-18.0f,3.5f,18.0f,0x0045d9e0,0.95f);
      rect(px+pw-18.0f,py+ph-3.5f,18.0f,3.5f,0x0033ff66,0.95f); rect(px+pw-3.5f,py+ph-18.0f,3.5f,18.0f,0x0033ff66,0.95f);

      text_s(px+10.0f,py+10.0f,"dBr",0x001a7a38,0.56f);
      text_s(px+104.0f,py+10.0f,"PEAK HOLD // FFT",0x001a7a38,0.58f);
    }

    /* 频谱槽与 dB 刻度 (y=152..1402, maxh=1250) */
    {
      const int base=1402, maxh=1250;
      const float bay_x=1784.0f, bay_y=152.0f, bay_w=254.0f;

      /* 深色采样槽底板与 dB 标尺 */
      rect(bay_x,bay_y,bay_w,(float)maxh,0x00030705,0.96f);
      rect(bay_x-2.0f,bay_y,2.0f,(float)maxh*0.22f,0x00e0553c,0.65f);
      rect(bay_x-2.0f,bay_y+(float)maxh*0.22f,2.0f,(float)maxh*0.78f,0x001a7a38,0.55f);

      /* 8 档主刻度 (0..-35 dB) + 半档辅刻度 */
      const char*db_lbl[8]={" 0","-5","-10","-15","-20","-25","-30","-35"};
      for(int k=0;k<8;k++){
        float gy=bay_y+(float)k*((float)maxh/7.0f);
        unsigned int gc=(k==0)?0x00e0553c:((k<=2)?0x00d9a441:0x001a7a38);
        rect(bay_x,gy,bay_w,(k==0||k==2)?1.5f:1.0f,(k==0||k==2)?gc:0x000e2618,(k==0||k==2)?0.55f:0.70f);
        rect(bay_x-9.0f,gy,9.0f,2.0f,gc,0.85f);
        text_s(1746.0f,gy-8.0f,db_lbl[k],gc,0.56f);
        if(k<7){
          float my=gy+(float)maxh/14.0f;
          rect(bay_x-5.0f,my,5.0f,1.5f,0x00143824,0.75f);
          rect(bay_x,my,bay_w,1.0f,0x00091810,0.45f);
        }
      }

      /* 14 根分槽分段 LED 柱 */
      for(int b=0;b<NBAR;b++){
        float sx=1786.0f+(float)b*18.0f;
        rect(sx-1.0f,bay_y,1.5f,(float)maxh,0x000b1d13,0.90f);
        rect(sx+1.0f,bay_y,14.0f,(float)maxh,0x0007120c,0.88f);

        int h=(int)(bar_lvl[b]*(float)maxh);
        if(h>maxh) h=maxh;
        for(int seg=0;seg<h;seg+=10){
          int sh=7; if(seg+sh>h) sh=h-seg;
          float frac=(float)(seg+sh)/(float)maxh;
          float sy=(float)(base-seg-sh);
          rect(sx+2.0f,sy,12.0f,(float)sh,heat(frac),0.95f);
          if(sh>=4) rect(sx+5.0f,sy+1.5f,6.0f,(float)sh-3.0f,0x00e6fff0,0.22f);
        }

        int ph=(int)(bar_peak[b]*(float)maxh);
        if(ph>2){
          if(ph>maxh) ph=maxh;
          unsigned int pcol=(bar_peak[b]>0.82f)?0x00e0553c:0x0045d9e0;
          rect(sx+1.0f,(float)(base-ph)-1.0f,14.0f,5.0f,pcol,0.38f);
          rect(sx+2.0f,(float)(base-ph),12.0f,3.0f,0x00e6fff0,0.95f);
        }

        /* 槽位底部活性指示点 */
        unsigned int dcol=(bar_lvl[b]>0.05f)?heat(bar_lvl[b]):0x000b1d13;
        rect(sx+2.0f,1408.0f,12.0f,4.0f,dcol,0.92f);
      }
      rect(1786.0f+(float)NBAR*18.0f-1.0f,bay_y,1.5f,(float)maxh,0x000b1d13,0.90f);

      /* 底部频率标尺与基线 */
      rect(bay_x,1403.0f,bay_w,2.0f,0x0045d9e0,0.72f);
      text_s(1786.0f,1418.0f,"80",0x001a7a38,0.52f);
      text_s(1852.0f,1418.0f,"350",0x001a7a38,0.52f);
      text_s(1922.0f,1418.0f,"1.5K",0x001a7a38,0.52f);
      text_s(2002.0f,1418.0f,"6K",0x001a7a38,0.52f);
      text_s(1786.0f,1439.0f,"80Hz -- LOG -- 6kHz",0x0045d9e0,0.60f);
    }
  }

  time_t t=time(NULL); struct tm tm; localtime_r(&t,&tm);

  /* ---------- 顶栏：左中右分区 CRT 遥测条 (y=0..62) ---------- */
  {
    float top_pulse=0.5f+0.5f*sinf((float)(nowms()%62831L)*0.005f);
    for(float sy=10.0f;sy<56.0f;sy+=14.0f){
      rect(0.0f,sy,(float)LW,2.0f,0x0008160f,0.36f);
    }
    rect(0.0f,57.0f,(float)LW,1.5f,0x001a7a38,0.65f);
    rect(0.0f,59.5f,(float)LW,2.5f,0x0045d9e0,0.72f);

    /* 左区：设备标识 + GPU 帧率 (x=12..624, y=5..54) */
    {
      const float zx=12.0f, zy=5.0f, zw=612.0f, zh=49.0f;
      rect(zx,zy,zw,zh,0x0007120c,0.95f);
      rect(zx,zy,zw,2.0f,0x001a7a38,0.90f);
      rect(zx,zy+zh-2.0f,zw,2.0f,0x0045d9e0,0.65f);
      rect(zx,zy,2.0f,zh,0x001a7a38,0.85f);
      rect(zx+zw-2.0f,zy,2.0f,zh,0x0045d9e0,0.65f);
      rect(zx,zy,14.0f,3.5f,0x0033ff66,0.95f); rect(zx,zy,3.5f,14.0f,0x0033ff66,0.95f);
      rect(zx+zw-14.0f,zy,14.0f,3.5f,0x0045d9e0,0.95f); rect(zx+zw-3.5f,zy,3.5f,14.0f,0x0045d9e0,0.95f);

      float la=0.55f+0.45f*top_pulse;
      rect(zx+12.0f,zy+16.0f,12.0f,16.0f,0x0033ff66,la);
      rect(zx+14.5f,zy+19.0f,7.0f,10.0f,0x00e6fff0,la*0.55f);
      text_s(zx+34.0f,zy+12.0f,"MIPAD-2 // LATTE",0x0045d9e0,0.82f);

      rect(zx+284.0f,zy+8.0f,2.0f,zh-16.0f,0x001a7a38,0.70f);
      text_s(zx+300.0f,zy+14.0f,"GPU",0x001a7a38,0.68f);

      char fps_b[24];
      snprintf(fps_b,sizeof fps_b,"%3.0f FPS",g_fps);
      unsigned int fcol=(g_fps>=50.0f)?0x0033ff66:((g_fps>=25.0f)?0x00d9a441:0x00e0553c);
      text_s(zx+348.0f,zy+12.0f,fps_b,fcol,0.82f);

      float ffrac=g_fps/60.0f;
      if(ffrac<0.0f) ffrac=0.0f; if(ffrac>1.0f) ffrac=1.0f;
      rect(zx+464.0f,zy+14.0f,134.0f,20.0f,0x00040906,1.0f);
      rect(zx+464.0f,zy+14.0f,134.0f,1.5f,0x001a7a38,0.70f);
      for(int s=0;s<8;s++){
        float sx=zx+468.0f+(float)s*16.0f;
        int on=((float)s/8.0f)<ffrac;
        unsigned int sc=on?((s>=6)?0x0045d9e0:0x0033ff66):0x000b1d13;
        rect(sx,zy+18.0f,12.0f,12.0f,sc,on?0.95f:0.85f);
      }
    }

    /* 中区：日期时钟 + 当前通道状态 (x=636..1404, y=5..54) */
    {
      const float zx=636.0f, zy=5.0f, zw=768.0f, zh=49.0f;
      static const char*const wday_t[7]={"SUN","MON","TUE","WED","THU","FRI","SAT"};
      static const char*const pg_tag[7]={"CH-01 OVERVIEW","CH-02 SERVICES","CH-03 CONTROL","CH-04 NETWORK","CH-05 AUDIO","CH-06 RESERVED","CH-07 TERMINAL"};
      rect(zx,zy,zw,zh,0x0007120c,0.95f);
      rect(zx,zy,zw,2.0f,0x001a7a38,0.90f);
      rect(zx,zy+zh-2.0f,zw,2.0f,0x0045d9e0,0.65f);
      rect(zx,zy,2.0f,zh,0x001a7a38,0.85f);
      rect(zx+zw-2.0f,zy,2.0f,zh,0x0045d9e0,0.65f);
      rect(zx,zy,14.0f,3.5f,0x0045d9e0,0.95f); rect(zx,zy,3.5f,14.0f,0x0045d9e0,0.95f);
      rect(zx+zw-14.0f,zy,14.0f,3.5f,0x0033ff66,0.95f); rect(zx+zw-3.5f,zy,3.5f,14.0f,0x0033ff66,0.95f);

      char dt_b[24], tm_b[24], wd_b[12];
      int wd=(tm.tm_wday>=0&&tm.tm_wday<7)?tm.tm_wday:0;
      snprintf(dt_b,sizeof dt_b,"%04d-%02d-%02d",tm.tm_year+1900,tm.tm_mon+1,tm.tm_mday);
      snprintf(wd_b,sizeof wd_b,"[%s]",wday_t[wd]);
      snprintf(tm_b,sizeof tm_b,"%02d:%02d:%02d",tm.tm_hour,tm.tm_min,tm.tm_sec);

      text_s(zx+18.0f,zy+14.0f,"DATE",0x001a7a38,0.68f);
      text_s(zx+74.0f,zy+12.0f,dt_b,0x0045d9e0,0.86f);
      text_s(zx+222.0f,zy+14.0f,wd_b,0x0033ff66,0.72f);

      rect(zx+304.0f,zy+8.0f,2.0f,zh-16.0f,0x001a7a38,0.70f);
      text_s(zx+322.0f,zy+14.0f,"CLK",0x001a7a38,0.68f);
      int sec_on=(tm.tm_sec%2)==0;
      rect(zx+366.0f,zy+18.0f,8.0f,12.0f,sec_on?0x0033ff66:0x001a7a38,sec_on?0.95f:0.45f);
      text_s(zx+384.0f,zy+11.0f,tm_b,0x0033ff66,0.94f);

      rect(zx+520.0f,zy+8.0f,2.0f,zh-16.0f,0x001a7a38,0.70f);
      int pgi=(page>=0&&page<7)?page:0;
      text_s(zx+538.0f,zy+13.0f,pg_tag[pgi],0x0045d9e0,0.78f);
    }

    /* 右区：WiFi 遥测 + 电源电池 (x=1416..2036, y=5..54) */
    {
      const float zx=1416.0f, zy=5.0f, zw=620.0f, zh=49.0f;
      rect(zx,zy,zw,zh,0x0007120c,0.95f);
      rect(zx,zy,zw,2.0f,0x001a7a38,0.90f);
      rect(zx,zy+zh-2.0f,zw,2.0f,0x0045d9e0,0.65f);
      rect(zx,zy,2.0f,zh,0x001a7a38,0.85f);
      rect(zx+zw-2.0f,zy,2.0f,zh,0x0045d9e0,0.65f);
      rect(zx,zy,14.0f,3.5f,0x0045d9e0,0.95f); rect(zx,zy,3.5f,14.0f,0x0045d9e0,0.95f);
      rect(zx+zw-14.0f,zy,14.0f,3.5f,0x0033ff66,0.95f); rect(zx+zw-3.5f,zy,3.5f,14.0f,0x0033ff66,0.95f);

      /* WiFi RF 子区 (x=1428..1732) */
      int lv=wifi_cur_sig;
      int bars=(lv>=-55)?4:((lv>=-65)?3:((lv>=-75)?2:1));
      if(!wifi_cur[0]) bars=0;
      rect(zx+12.0f,zy+17.0f,10.0f,14.0f,wifi_cur[0]?0x0033ff66:0x00e0553c,0.92f);
      rect(zx+14.0f,zy+20.0f,6.0f,8.0f,0x00e6fff0,0.45f);
      text_s(zx+28.0f,zy+15.0f,"RF",0x001a7a38,0.66f);

      if(wifi_cur[0]){
        char ssid_b[36]; int si=0, di=0; float sw=0.0f;
        while(wifi_cur[si] && di<32){
          unsigned char c=(unsigned char)wifi_cur[si];
          int clen=(c>=0xF0)?4:((c>=0xE0)?3:((c>=0xC0)?2:1));
          float cw=(clen>1)?(28.0f*0.70f):(14.0f*0.70f);
          if(sw+cw>114.0f || di+clen>32) break;
          for(int k=0;k<clen&&wifi_cur[si];k++) ssid_b[di++]=wifi_cur[si++];
          sw+=cw;
        }
        ssid_b[di]=0;
        text_s(zx+58.0f,zy+14.0f,ssid_b[0]?ssid_b:"WLAN",0x0045d9e0,0.70f);
      } else {
        text_s(zx+58.0f,zy+14.0f,"OFFLINE",0x00e0553c,0.70f);
      }

      /* 信号格槽 */
      rect(zx+182.0f,zy+9.0f,48.0f,31.0f,0x00040906,1.0f);
      for(int i=0;i<4;i++){
        float hh=7.0f+(float)i*5.5f;
        float bx=zx+186.0f+(float)i*11.0f;
        unsigned int cc=(i<bars)?(bars>=3?0x0033ff66:0x00d9a441):0x000d2417;
        rect(bx,zy+36.0f-hh,8.0f,hh,cc,1.0f);
      }
      if(wifi_cur[0]){
        char wb[16]; snprintf(wb,sizeof wb,"%ddBm",lv);
        unsigned int wc=(bars>=3)?0x0033ff66:0x00d9a441;
        text_s(zx+236.0f,zy+15.0f,wb,wc,0.68f);
      } else {
        text_s(zx+236.0f,zy+15.0f,"--dBm",0x00e0553c,0.68f);
      }

      /* 与下方频谱区左沿 x=1738 对齐的垂直分隔线 */
      rect(1738.0f,zy+6.0f,2.0f,zh-12.0f,0x0045d9e0,0.65f);

      /* 电源/电池子区 (x=1748..2028) */
      unsigned int mcol=(bat_mode==1)?0x0066ff88:((bat_mode==2)?0x0045d9e0:((soc_pct<=15)?0x00e0553c:0x00d9a441));
      const char*mtag=(bat_mode==1)?"CHG":((bat_mode==2)?"STB":"BAT");
      rect(1750.0f,zy+17.0f,10.0f,14.0f,mcol,0.92f);
      rect(1752.0f,zy+20.0f,6.0f,8.0f,0x00e6fff0,0.45f);
      text_s(1766.0f,zy+15.0f,mtag,mcol,0.70f);

      unsigned int bcol=(soc_pct<=15)?0x00e0553c:((soc_pct<=30)?0x00d9a441:0x0033ff66);
      if(bat_mode==1) bcol=0x0066ff88;
      char pb[12]; snprintf(pb,sizeof pb,"%3d%%",soc_pct);
      text_s(1814.0f,zy+12.0f,pb,bcol,0.82f);

      float bx=1888.0f, by=zy+9.0f, bw=120.0f, bh=30.0f;
      rect(bx,by,bw,bh,(bat_mode==1)?0x0066ff88:0x001a7a38,1.0f);
      rect(bx+2.0f,by+2.0f,bw-4.0f,bh-4.0f,0x00040906,1.0f);
      rect(bx+bw,by+8.0f,6.0f,bh-16.0f,(bat_mode==1)?0x0066ff88:0x001a7a38,1.0f);
      int ncells=(soc_pct+5)/10;
      if(soc_pct>0 && ncells<1) ncells=1;
      if(ncells>10) ncells=10;
      for(int c=0;c<10;c++){
        float cx=bx+5.0f+(float)c*11.1f;
        int on=(c<ncells);
        unsigned int cc=on?bcol:0x000b1d13;
        rect(cx,by+5.0f,9.0f,bh-10.0f,cc,on?0.95f:0.85f);
        if(on) rect(cx+1.5f,by+7.0f,6.0f,3.0f,0x00e6fff0,0.28f);
      }
    }
  }



  if(page==0){
  /* ---------- 中间区域：复古 CRT / 工业航电气象终端 (x=632..1036, y=64..1466) ---------- */
  {
    #define WX_PANEL(px,py,pw,ph) do { \
      float _x=(px), _y=(py), _w=(pw), _h=(ph); \
      rect(_x,_y,_w,_h,0x00050b08,0.92f); \
      rect(_x,_y,_w,2.0f,0x001a7a38,0.85f); \
      rect(_x,_y+_h-2.0f,_w,2.0f,0x001a7a38,0.85f); \
      rect(_x,_y,2.0f,_h,0x001a7a38,0.85f); \
      rect(_x+_w-2.0f,_y,2.0f,_h,0x0045d9e0,0.65f); \
      rect(_x+4.0f,_y+4.0f,_w-8.0f,1.0f,0x001a7a38,0.35f); \
      rect(_x+4.0f,_y+_h-5.0f,_w-8.0f,1.0f,0x001a7a38,0.35f); \
      rect(_x+4.0f,_y+4.0f,1.0f,_h-8.0f,0x001a7a38,0.35f); \
      rect(_x+_w-5.0f,_y+4.0f,1.0f,_h-8.0f,0x0045d9e0,0.28f); \
      rect(_x,_y,20.0f,3.5f,0x0033ff66,0.95f); rect(_x,_y,3.5f,20.0f,0x0033ff66,0.95f); \
      rect(_x+_w-20.0f,_y,20.0f,3.5f,0x0045d9e0,0.95f); rect(_x+_w-3.5f,_y,3.5f,20.0f,0x0045d9e0,0.95f); \
      rect(_x,_y+_h-3.5f,20.0f,3.5f,0x0045d9e0,0.95f); rect(_x,_y+_h-20.0f,3.5f,20.0f,0x0045d9e0,0.95f); \
      rect(_x+_w-20.0f,_y+_h-3.5f,20.0f,3.5f,0x0033ff66,0.95f); rect(_x+_w-3.5f,_y+_h-20.0f,3.5f,20.0f,0x0033ff66,0.95f); \
    } while(0)

    #define WX_DASH(dx0,dx1,dy) do { \
      for(float _dx=(dx0); _dx<(dx1)-4.0f; _dx+=11.0f) \
        rect(_dx,(dy),6.0f,2.0f,0x001a7a38,0.75f); \
    } while(0)

    #define WX_DOTS(dx0,dx1,dy) do { \
      for(float _dx=(dx0); _dx<(dx1)-2.0f; _dx+=8.0f) \
        rect(_dx,(dy),2.5f,2.0f,0x001a7a38,0.52f); \
    } while(0)

    #define WX_BAR(bx,by,bw,bh,nseg,frac_expr,active_flag) do { \
      float _bx=(bx), _by=(by), _bw=(bw), _bh=(bh), _fr=(frac_expr); \
      int _ns=(nseg), _act=(active_flag); \
      if(_fr<0.0f) _fr=0.0f; if(_fr>1.0f) _fr=1.0f; \
      rect(_bx-3.0f,_by-2.0f,_bw+6.0f,_bh+4.0f,0x001a7a38,0.75f); \
      rect(_bx-1.5f,_by-0.5f,_bw+3.0f,_bh+1.0f,0x00040906,1.0f); \
      float _st=_bw/(float)_ns; \
      for(int _s=0;_s<_ns;_s++){ \
        float _sf=(float)(_s+1)/(float)_ns; \
        float _sx=_bx+(float)_s*_st+1.2f, _sw=_st-2.4f; \
        if(_sw<1.5f) _sw=1.5f; \
        if(_act && _fr>0.005f && ((float)_s/(float)_ns)<_fr){ \
          unsigned int _lc=heat(_sf*0.92f); \
          rect(_sx,_by,_sw,_bh,_lc,0.95f); \
          rect(_sx,_by+2.5f,_sw,(_bh>7.0f)?(_bh-5.0f):2.0f,0x00e6fff0,0.24f); \
        } else { \
          rect(_sx,_by+1.5f,_sw,_bh-3.0f,0x000b1d13,0.88f); \
        } \
      } \
    } while(0)

    const float WX=634.0f, WW=400.0f, WXE=WX+WW;
    const float IX=WX+14.0f, IW=WW-28.0f, IXE=IX+IW;
    float wpulse=0.5f+0.5f*sinf((float)(nowms()%62831L)*0.005f);
    char wb[96];

    /* CRT 底板与扫描线（严格限制在 x=632..1036, y=64..1466）*/
    rect(632.0f,64.0f,404.0f,1402.0f,0x00040806,1.0f);
    for(float sy=72.0f;sy<1464.0f;sy+=14.0f){
      rect(634.0f,sy,400.0f,2.0f,0x0008160f,0.38f);
    }

    /* ---- 0. 顶气象遥测条 (y=68..112, 与左右栏齐平) ---- */
    {
      rect(WX,68.0f,WW,44.0f,0x0007120c,0.95f);
      rect(WX,68.0f,WW,2.0f,0x001a7a38,0.90f);
      rect(WX,110.0f,WW,2.0f,0x0045d9e0,0.65f);
      rect(WX,68.0f,14.0f,4.0f,0x0045d9e0,1.0f); rect(WX,68.0f,4.0f,16.0f,0x0045d9e0,1.0f);
      rect(WXE-14.0f,68.0f,14.0f,4.0f,0x0045d9e0,1.0f); rect(WXE-4.0f,68.0f,4.0f,16.0f,0x0045d9e0,1.0f);

      float la=0.55f+0.45f*wpulse;
      unsigned int lc=wx_ok?0x0033ff66:0x00d9a441;
      rect(WX+12.0f,81.0f,12.0f,16.0f,lc,la);
      rect(WX+14.5f,84.0f,7.0f,10.0f,0x00e6fff0,la*0.55f);
      text_s(WX+32.0f,79.0f,"WX-ATMOS // MET",0x0045d9e0,0.76f);

      if(wx_ok && wx_update[0]) snprintf(wb,sizeof wb,"UPD %s",wx_update);
      else snprintf(wb,sizeof wb,"%s",wx_ok?"LIVE":"SYNCING");
      float uw=txt_w(wb,0.70f);
      text_s(WXE-12.0f-uw,81.0f,wb,wx_ok?0x0033ff66:0x00d9a441,0.70f);
    }

    /* ---- 1. 主气象与定位控制台 (y=120..540, h=420) ---- */
    {
      const float py=120.0f, ph=420.0f;
      WX_PANEL(WX,py,WW,ph);
      text_s(IX,py+9.0f,"WX // 气象台站",0x0045d9e0,0.78f);

      const char*st_tag=wx_ok?"[ONLINE]":"[WAIT]";
      unsigned int st_col=wx_ok?0x0033ff66:0x00d9a441;
      float stw=txt_w(st_tag,0.68f);
      rect(IXE-stw-14.0f,py+14.0f,8.0f,12.0f,st_col,wx_ok?0.92f:(0.45f+0.55f*wpulse));
      rect(IXE-stw-12.0f,py+16.5f,4.0f,7.0f,0x00e6fff0,0.45f);
      text_s(IXE-stw,py+11.0f,st_tag,st_col,0.68f);
      WX_DASH(IX,IXE,py+38.0f);

      /* 城市与定位状态条 (y=166..226) */
      const char*city_s=wx_city[0]?wx_city:"天气未启用";
      float csc=1.10f;
      if(txt_w(city_s,csc)>204.0f) csc=0.88f;
      text_s(IX,py+46.0f,city_s,wx_city[0]?0x0033ff66:0x00d9a441,csc);

      const char*gmode=wx_manual?"手动":(wx_city[0]?"显式配置":"未配置");
      unsigned int gcol=wx_manual?0x00d9a441:(wx_city[0]?0x0033ff66:0x00d9a441);
      float gmw=txt_w(gmode,0.66f);
      rect(IXE-gmw-14.0f,py+51.0f,8.0f,11.0f,gcol,wx_city[0]?0.92f:(0.45f+0.55f*wpulse));
      rect(IXE-gmw-12.0f,py+53.0f,4.0f,7.0f,0x00e6fff0,0.40f);
      text_s(IXE-gmw,py+48.0f,gmode,gcol,0.66f);

      if(wx_lat!=0.0f || wx_lon!=0.0f){
        snprintf(wb,sizeof wb,"%.2f°%c %.2f°%c",
                 fabsf(wx_lat),(wx_lat>=0.0f)?'N':'S',
                 fabsf(wx_lon),(wx_lon>=0.0f)?'E':'W');
      } else {
        snprintf(wb,sizeof wb,"LAT --  LON --");
      }
      text_s(IX,py+84.0f,wb,0x001a7a38,0.56f);

      if(wx_region[0]) snprintf(wb,sizeof wb,"%s · 中国",wx_region);
      else snprintf(wb,sizeof wb,"中国 · --");
      float rgw=txt_w(wb,0.60f);
      text_s(IXE-rgw,py+83.0f,wb,wx_region[0]?0x0045d9e0:0x001a7a38,0.60f);

      /* 主温度 & 天气状况 CRT 示波窗 (y=232..414, h=182) */
      {
        const float sx=IX, sy=py+112.0f, sw=IW, sh=182.0f;
        rect(sx,sy,sw,sh,0x00030705,0.96f);
        rect(sx,sy,sw,1.5f,0x001a7a38,0.78f);
        rect(sx,sy+sh-1.5f,sw,1.5f,0x001a7a38,0.78f);
        rect(sx,sy,10.0f,2.5f,0x0045d9e0,0.85f); rect(sx,sy,2.5f,10.0f,0x0045d9e0,0.85f);
        rect(sx+sw-10.0f,sy,10.0f,2.5f,0x0045d9e0,0.85f); rect(sx+sw-2.5f,sy,2.5f,10.0f,0x0045d9e0,0.85f);
        rect(sx+186.0f,sy+10.0f,1.0f,118.0f,0x001a7a38,0.42f);

        /* 左区：超大温度 */
        if(wx_ok){
          char tb[16]; snprintf(tb,sizeof tb,"%.0f",wx_temp);
          float tsc=(strlen(tb)>=3)?2.38f:2.82f;
          float tw=text_s_w(tb,tsc);
          unsigned int tcol=(wx_temp>=35.0f)?0x00e0553c:((wx_temp>=29.0f)?0x00d9a441:((wx_temp<=5.0f)?0x0045d9e0:0x0033ff66));
          text_s(sx+10.0f,sy+6.0f,"TEMP // CUR",0x001a7a38,0.50f);
          text_s(sx+10.0f,sy+24.0f,tb,tcol,tsc);
          text_s(sx+10.0f+tw+4.0f,sy+32.0f,"°C",0x001a7a38,0.92f);
        } else {
          text_s(sx+10.0f,sy+6.0f,"TEMP // WAIT",0x00d9a441,0.50f);
          text_s(sx+18.0f,sy+24.0f,"--",0x001a7a38,2.70f);
          text_s(sx+104.0f,sy+32.0f,"°C",0x001a7a38,0.92f);
        }

        /* 右区：天气状态 + 几何图标 + 体感 */
        if(wx_ok && wx_code>=0) snprintf(wb,sizeof wb,"WMO // %02d",wx_code);
        else snprintf(wb,sizeof wb,"COND // SYNC");
        text_s(sx+198.0f,sy+6.0f,wb,0x001a7a38,0.50f);

        wx_icon(sx+224.0f,sy+58.0f,38.0f,wx_ok?wx_code:-1,wpulse);

        const char*desc_s=wx_ok?(wx_desc[0]?wx_desc:wmo_desc(wx_code)):"等待网络";
        unsigned int dcol=0x00d9a441;
        if(wx_ok){
          dcol=(wx_code==0||wx_code==1)?0x0066ff99:
               ((wx_code<=3||wx_code==45||wx_code==48)?0x0045d9e0:
               ((wx_code>=95)?0x00e0553c:0x00d9a441));
        }
        float dsc=(txt_w(desc_s,0.90f)>106.0f)?0.76f:0.90f;
        text_s(sx+256.0f,sy+42.0f,desc_s,dcol,dsc);

        if(wx_ok && wx_feels>-900.0f){
          snprintf(wb,sizeof wb,"体感 %.0f°C",wx_feels);
          unsigned int fcol=(wx_feels>=32.0f)?0x00d9a441:((wx_feels<=4.0f)?0x0045d9e0:0x0033ff66);
          rect(sx+198.0f,sy+102.0f,6.0f,10.0f,fcol,0.90f);
          text_s(sx+210.0f,sy+97.0f,wb,fcol,0.68f);
        } else if(wx_ok){
          text_s(sx+198.0f,sy+97.0f,"体感 --°C",0x001a7a38,0.68f);
        } else {
          text_s(sx+198.0f,sy+97.0f,"获取气象中…",0x00d9a441,0.64f);
        }

        /* 底部刻度尺：今日最低..当前..最高温度标尺 (y=sy+132..sy+178) */
        rect(sx+8.0f,sy+132.0f,sw-16.0f,1.0f,0x001a7a38,0.45f);
        int has_mm=(wx_ok && wx_tmax>-900.0f && wx_tmin>-900.0f);
        if(has_mm) snprintf(wb,sizeof wb,"低 %.0f°",wx_tmin);
        else snprintf(wb,sizeof wb,"低 --°");
        text_s(sx+10.0f,sy+146.0f,wb,has_mm?0x0045d9e0:0x001a7a38,0.62f);

        if(has_mm) snprintf(wb,sizeof wb,"高 %.0f°",wx_tmax);
        else snprintf(wb,sizeof wb,"高 --°");
        float htw=txt_w(wb,0.62f);
        text_s(sx+sw-10.0f-htw,sy+146.0f,wb,has_mm?0x00d9a441:0x001a7a38,0.62f);

        const float tx0=sx+88.0f, ty0=sy+149.0f, tw0=sw-176.0f, th0=10.0f;
        rect(tx0,ty0,tw0,th0,0x0007120c,1.0f);
        rect(tx0,ty0,tw0,1.0f,0x001a7a38,0.75f);
        rect(tx0,ty0+th0-1.0f,tw0,1.0f,0x001a7a38,0.75f);
        for(int k=0;k<=8;k++){
          float kx=tx0+tw0*((float)k/8.0f);
          float kh=(k%2==0)?5.0f:3.0f;
          rect(kx-0.5f,ty0+th0+1.0f,1.5f,kh,0x001a7a38,(k%2==0)?0.85f:0.55f);
        }
        if(has_mm && wx_tmax>wx_tmin){
          float frac=(wx_temp-wx_tmin)/(wx_tmax-wx_tmin);
          if(frac<0.0f) frac=0.0f; if(frac>1.0f) frac=1.0f;
          int nticks=16;
          float sw_t=tw0/(float)nticks;
          for(int s=0;s<nticks;s++){
            float sf=(float)(s+0.5f)/(float)nticks;
            unsigned int sc=lerp_col(0x0045d9e0,0x00d9a441,sf);
            rect(tx0+(float)s*sw_t+1.0f,ty0+2.0f,sw_t-2.0f,th0-4.0f,sc,(sf<=frac)?0.92f:0.20f);
          }
          float mx=tx0+frac*tw0;
          rect(mx-2.0f,ty0-4.0f,4.0f,th0+8.0f,0x00e6fff0,0.96f);
        }
      }

      /* 底部双子卡：高低温振幅 + 日出日落/更新时间 (y=424..526, h=102) */
      {
        const float cy0=py+304.0f, ch0=102.0f, cw0=180.0f;
        /* 左卡：高低温 */
        rect(IX,cy0,cw0,ch0,0x0007120c,0.94f);
        rect(IX,cy0,cw0,1.5f,0x001a7a38,0.70f);
        rect(IX,cy0+ch0-1.5f,cw0,1.5f,0x001a7a38,0.70f);
        rect(IX,cy0,3.5f,ch0,0x00d9a441,0.85f);
        text_s(IX+12.0f,cy0+8.0f,"RANGE // 高低温",0x001a7a38,0.56f);
        if(wx_ok && wx_tmax>-900.0f && wx_tmin>-900.0f){
          snprintf(wb,sizeof wb,"%.0f° / %.0f°",wx_tmax,wx_tmin);
          text_s(IX+12.0f,cy0+34.0f,wb,0x0033ff66,0.90f);
          snprintf(wb,sizeof wb,"日温差 %.0f°C",wx_tmax-wx_tmin);
          text_s(IX+12.0f,cy0+70.0f,wb,0x0045d9e0,0.58f);
        } else {
          text_s(IX+12.0f,cy0+34.0f,"--° / --°",0x001a7a38,0.90f);
          text_s(IX+12.0f,cy0+70.0f,"等待极值数据",0x001a7a38,0.58f);
        }

        /* 右卡：日出日落 & 更新时间 */
        const float rx0=IX+cw0+12.0f;
        rect(rx0,cy0,cw0,ch0,0x0007120c,0.94f);
        rect(rx0,cy0,cw0,1.5f,0x001a7a38,0.70f);
        rect(rx0,cy0+ch0-1.5f,cw0,1.5f,0x001a7a38,0.70f);
        rect(rx0,cy0,3.5f,ch0,0x0045d9e0,0.85f);
        text_s(rx0+12.0f,cy0+8.0f,"SOLAR // 日照更新",0x001a7a38,0.56f);
        snprintf(wb,sizeof wb,"日出 %s",(wx_ok && wx_sunrise[0])?wx_sunrise:"--:--");
        text_s(rx0+12.0f,cy0+31.0f,wb,(wx_ok && wx_sunrise[0])?0x00d9a441:0x001a7a38,0.60f);
        snprintf(wb,sizeof wb,"日落 %s",(wx_ok && wx_sunset[0])?wx_sunset:"--:--");
        text_s(rx0+12.0f,cy0+54.0f,wb,(wx_ok && wx_sunset[0])?0x0045d9e0:0x001a7a38,0.60f);
        snprintf(wb,sizeof wb,"更新 %s",(wx_ok && wx_update[0])?wx_update:"--:--");
        text_s(rx0+12.0f,cy0+77.0f,wb,(wx_ok && wx_update[0])?0x0033ff66:0x001a7a38,0.58f);
      }
    }

    /* ---- 2. 大气四维仪表矩阵：体感 / 湿度 / 风速 / 降水 (y=552..866, h=314) ---- */
    {
      const float py=552.0f, ph=314.0f;
      WX_PANEL(WX,py,WW,ph);
      text_s(IX,py+9.0f,"ATMOS // 四维传感",0x0045d9e0,0.78f);
      float rw=txt_w("4-CH GAUGE",0.66f);
      text_s(IXE-rw,py+11.0f,"4-CH GAUGE",0x001a7a38,0.66f);
      WX_DASH(IX,IXE,py+38.0f);

      static const char*const ch_cn[4]={"体感","湿度","风速","降水"};
      static const char*const ch_en[4]={"FEELS","HUMID","WIND","PRECIP"};
      static const char*const ch_min[4]={"-5°","0%","0","0%"};
      static const char*const ch_max[4]={"40°","100%","15m/s","100%"};

      for(int k=0;k<4;k++){
        float ry=py+46.0f+(float)k*64.0f, rh=56.0f;
        float frac=0.0f;
        int valid=wx_ok;
        unsigned int scol=0x001a7a38;

        if(k==0){
          valid=(wx_ok && wx_feels>-900.0f);
          if(valid){
            frac=(wx_feels+5.0f)/45.0f;
            snprintf(wb,sizeof wb,"%.0f°C",wx_feels);
            scol=(wx_feels>=32.0f)?0x00d9a441:((wx_feels<=4.0f)?0x0045d9e0:0x0033ff66);
          } else snprintf(wb,sizeof wb,"--");
        } else if(k==1){
          if(valid){
            frac=wx_hum/100.0f;
            snprintf(wb,sizeof wb,"%.0f%%",wx_hum);
            scol=(wx_hum>=82.0f)?0x00d9a441:((wx_hum<=25.0f)?0x00d9a441:0x0045d9e0);
          } else snprintf(wb,sizeof wb,"--");
        } else if(k==2){
          if(valid){
            frac=wx_wind/15.0f;
            snprintf(wb,sizeof wb,"%.1f m/s",wx_wind);
            scol=(wx_wind>=10.0f)?0x00e0553c:((wx_wind>=5.5f)?0x00d9a441:0x0033ff66);
          } else snprintf(wb,sizeof wb,"--");
        } else {
          if(valid){
            frac=(float)wx_pop/100.0f;
            snprintf(wb,sizeof wb,"%d%%",wx_pop);
            scol=(wx_pop>=60)?0x00e0553c:((wx_pop>=30)?0x00d9a441:0x0045d9e0);
          } else snprintf(wb,sizeof wb,"--");
        }

        rect(IX,ry,IW,rh,0x0007120c,0.92f);
        rect(IX,ry,IW,1.0f,0x001a7a38,0.45f);
        rect(IX,ry,4.0f,rh,valid?scol:0x001a7a38,0.95f);

        /* 状态信号灯 */
        rect(IX+10.0f,ry+11.0f,7.0f,12.0f,valid?scol:0x000b1d13,valid?0.92f:0.85f);
        if(valid) rect(IX+11.5f,ry+13.5f,4.0f,7.0f,0x00e6fff0,0.45f);

        text_s(IX+24.0f,ry+7.0f,ch_cn[k],valid?0x0045d9e0:0x001a7a38,0.72f);
        text_s(IX+24.0f,ry+34.0f,ch_en[k],0x001a7a38,0.46f);
        text_s(IX+88.0f,ry+7.0f,wb,scol,0.74f);

        const float bx=IX+196.0f, by=ry+11.0f, bw=164.0f, bh=14.0f;
        WX_BAR(bx,by,bw,bh,14,frac,valid);

        /* 仪表刻度线与起止标尺 */
        for(int t=0;t<=4;t++){
          float tx1=bx+bw*((float)t/4.0f);
          rect(tx1-0.5f,by+bh+3.0f,1.5f,(t%2==0)?5.0f:3.0f,0x001a7a38,0.75f);
        }
        text_s(bx,by+bh+9.0f,ch_min[k],0x001a7a38,0.44f);
        float mw=txt_w(ch_max[k],0.44f);
        text_s(bx+bw-mw,by+bh+9.0f,ch_max[k],0x001a7a38,0.44f);
      }
    }

    /* ---- 3. 微型温度趋势示波器 (y=878..1136, h=258) ---- */
    {
      const float py=878.0f, ph=258.0f;
      WX_PANEL(WX,py,WW,ph);
      text_s(IX,py+9.0f,"TREND // 温差波形",0x0045d9e0,0.78f);

      if(wx_ok && wx_nday>=2){
        float dlt=wx_dmax[1]-wx_dmax[0];
        unsigned int dc=(dlt>=1.5f)?0x00d9a441:((dlt<=-1.5f)?0x0045d9e0:0x0033ff66);
        if(dlt>=1.5f) snprintf(wb,sizeof wb,"▲ +%.0f°",dlt);
        else if(dlt<=-1.5f) snprintf(wb,sizeof wb,"▼ %.0f°",dlt);
        else snprintf(wb,sizeof wb,"● 平稳");
        float dw=txt_w(wb,0.68f);
        text_s(IXE-dw,py+11.0f,wb,dc,0.68f);
      } else {
        float dw=txt_w("[NO TRACE]",0.64f);
        text_s(IXE-dw,py+11.0f,"[NO TRACE]",0x001a7a38,0.64f);
      }
      WX_DASH(IX,IXE,py+38.0f);

      const float sx=IX, sy=py+48.0f, sw=IW, sh=196.0f;
      rect(sx,sy,sw,sh,0x00030705,0.96f);
      rect(sx,sy,sw,1.0f,0x001a7a38,0.65f);
      rect(sx,sy+sh-1.0f,sw,1.0f,0x001a7a38,0.65f);

      /* 图例 */
      rect(sx+sw-108.0f,sy+8.0f,8.0f,4.0f,0x00d9a441,0.95f);
      text_s(sx+sw-96.0f,sy+4.0f,"高",0x00d9a441,0.52f);
      rect(sx+sw-60.0f,sy+8.0f,8.0f,4.0f,0x0045d9e0,0.95f);
      text_s(sx+sw-48.0f,sy+4.0f,"低",0x0045d9e0,0.52f);
      text_s(sx+10.0f,sy+4.0f,"72H ENVELOPE",0x001a7a38,0.48f);

      const float gx=sx+48.0f, gy=sy+38.0f, gw=sw-64.0f, gh=110.0f;
      WX_DOTS(gx,gx+gw,gy);
      WX_DOTS(gx,gx+gw,gy+gh*0.5f);
      WX_DOTS(gx,gx+gw,gy+gh);

      int nd=(wx_ok && wx_nday>0)?((wx_nday<3)?wx_nday:3):0;
      if(nd>0){
        float tmin_g=wx_dmin[0], tmax_g=wx_dmax[0];
        for(int i=0;i<nd;i++){
          if(wx_dmin[i]<tmin_g) tmin_g=wx_dmin[i];
          if(wx_dmax[i]>tmax_g) tmax_g=wx_dmax[i];
        }
        if(wx_temp>-900.0f){
          if(wx_temp<tmin_g) tmin_g=wx_temp;
          if(wx_temp>tmax_g) tmax_g=wx_temp;
        }
        float pad=1.5f;
        tmin_g-=pad; tmax_g+=pad;
        float span=tmax_g-tmin_g; if(span<4.0f) span=4.0f;

        /* Y 轴温度刻度 */
        snprintf(wb,sizeof wb,"%.0f°",tmax_g);
        text_s(sx+6.0f,gy-7.0f,wb,0x001a7a38,0.48f);
        snprintf(wb,sizeof wb,"%.0f°",(tmax_g+tmin_g)*0.5f);
        text_s(sx+6.0f,gy+gh*0.5f-7.0f,wb,0x001a7a38,0.48f);
        snprintf(wb,sizeof wb,"%.0f°",tmin_g);
        text_s(sx+6.0f,gy+gh-7.0f,wb,0x001a7a38,0.48f);

        float nx[3], yhi[3], ylo[3];
        for(int i=0;i<nd;i++){
          if(nd==1) nx[i]=gx+gw*0.5f;
          else if(nd==2) nx[i]=gx+44.0f+(float)i*(gw-88.0f);
          else nx[i]=gx+34.0f+(float)i*((gw-68.0f)*0.5f);
          yhi[i]=gy+gh*(1.0f-(wx_dmax[i]-tmin_g)/span);
          ylo[i]=gy+gh*(1.0f-(wx_dmin[i]-tmin_g)/span);
        }

        /* 垂直温差连接柱 */
        for(int i=0;i<nd;i++){
          float rh=ylo[i]-yhi[i]; if(rh<2.0f) rh=2.0f;
          rect(nx[i]-1.5f,yhi[i],3.0f,rh,0x001a7a38,0.52f);
        }
        /* 高温 / 低温 CRT 趋势折线 */
        for(int i=0;i<nd-1;i++){
          wx_line(nx[i],yhi[i],nx[i+1],yhi[i+1],3.0f,0x00d9a441,0.94f);
          wx_line(nx[i],ylo[i],nx[i+1],ylo[i+1],3.0f,0x0045d9e0,0.94f);
        }
        /* 节点与数值标注 */
        for(int i=0;i<nd;i++){
          rect(nx[i]-4.5f,yhi[i]-4.5f,9.0f,9.0f,0x00d9a441,0.98f);
          rect(nx[i]-2.0f,yhi[i]-2.0f,4.0f,4.0f,0x00e6fff0,0.90f);
          rect(nx[i]-4.5f,ylo[i]-4.5f,9.0f,9.0f,0x0045d9e0,0.98f);
          rect(nx[i]-2.0f,ylo[i]-2.0f,4.0f,4.0f,0x00e6fff0,0.90f);

          snprintf(wb,sizeof wb,"%.0f°",wx_dmax[i]);
          float w1=txt_w(wb,0.54f);
          text_s(nx[i]-w1*0.5f,yhi[i]-20.0f,wb,0x00d9a441,0.54f);

          snprintf(wb,sizeof wb,"%.0f°",wx_dmin[i]);
          float w2=txt_w(wb,0.54f);
          text_s(nx[i]-w2*0.5f,ylo[i]+5.0f,wb,0x0045d9e0,0.54f);

          float dw_l=txt_w(wx_dlabel[i],0.58f);
          text_s(nx[i]-dw_l*0.5f,sy+sh-22.0f,wx_dlabel[i],(i==0)?0x0033ff66:0x001a7a38,0.58f);
        }
        /* 当前温度脉冲光标（落在第 0 天纵轴）*/
        if(wx_temp>-900.0f){
          float ycur=gy+gh*(1.0f-(wx_temp-tmin_g)/span);
          float ma=0.60f+0.40f*wpulse;
          rect(nx[0]-8.0f,ycur-1.5f,16.0f,3.0f,0x0033ff66,ma);
          rect(nx[0]-4.0f,ycur-4.0f,8.0f,8.0f,0x00e6fff0,ma);
          text_s(nx[0]+10.0f,ycur-9.0f,"NOW",0x0033ff66,0.48f);
        }
      } else {
        text_s(sx+6.0f,gy-7.0f,"--",0x001a7a38,0.48f);
        text_s(sx+6.0f,gy+gh-7.0f,"--",0x001a7a38,0.48f);
        const char*nt_msg="AWAITING THERMAL TRACE";
        float nw=txt_w(nt_msg,0.58f);
        text_s(gx+(gw-nw)*0.5f,gy+gh*0.5f-24.0f,nt_msg,0x001a7a38,0.58f);
        const char*nt_cn="无趋势数据";
        float ncw=txt_w(nt_cn,0.62f);
        text_s(gx+(gw-ncw)*0.5f,gy+gh*0.5f+8.0f,nt_cn,0x00d9a441,0.62f);
      }
    }

    /* ---- 4. 三日航电预报矩阵 (y=1148..1464, h=316) ---- */
    {
      const float py=1148.0f, ph=316.0f;
      WX_PANEL(WX,py,WW,ph);
      text_s(IX,py+9.0f,"FORECAST // 三日预报",0x0045d9e0,0.78f);
      float rw=txt_w("72H",0.68f);
      text_s(IXE-rw,py+11.0f,"72H",0x001a7a38,0.68f);
      WX_DASH(IX,IXE,py+38.0f);

      if(wx_ok && wx_nday>0){
        int nd=(wx_nday<3)?wx_nday:3;
        float gmin=wx_dmin[0], gmax=wx_dmax[0];
        for(int i=1;i<nd;i++){
          if(wx_dmin[i]<gmin) gmin=wx_dmin[i];
          if(wx_dmax[i]>gmax) gmax=wx_dmax[i];
        }
        float gspan=gmax-gmin; if(gspan<1.0f) gspan=1.0f;

        for(int i=0;i<nd;i++){
          float cy=py+48.0f+(float)i*86.0f, ch=78.0f;
          int dc_code=wx_dcode[i];
          unsigned int dc=(dc_code==0||dc_code==1)?0x0066ff99:
                          ((dc_code<=3||dc_code==45||dc_code==48)?0x0045d9e0:
                          ((dc_code>=95)?0x00e0553c:0x00d9a441));

          rect(IX,cy,IW,ch,0x0007120c,0.94f);
          rect(IX,cy,IW,1.0f,0x001a7a38,0.50f);
          rect(IX,cy+ch-1.0f,IW,1.0f,0x001a7a38,0.50f);
          rect(IX,cy,4.0f,ch,dc,0.96f);

          text_s(IX+14.0f,cy+10.0f,wx_dlabel[i],(i==0)?0x0033ff66:0x0045d9e0,0.78f);
          text_s(IX+14.0f,cy+44.0f,wmo_desc(dc_code),dc,0.66f);

          wx_icon(IX+124.0f,cy+39.0f,28.0f,dc_code,wpulse);

          /* 右侧：高/低温文字 + 全局相对温区条 */
          char mx_b[16], mn_b[16];
          snprintf(mx_b,sizeof mx_b,"%.0f°",wx_dmax[i]);
          snprintf(mn_b,sizeof mn_b,"%.0f°",wx_dmin[i]);
          float w_mn=txt_w(mn_b,0.74f);
          float w_sp=txt_w(" / ",0.74f);
          float w_mx=txt_w(mx_b,0.74f);
          float tx_r=IXE-12.0f;
          text_s(tx_r-w_mn,cy+10.0f,mn_b,0x0045d9e0,0.74f);
          text_s(tx_r-w_mn-w_sp,cy+10.0f," / ",0x001a7a38,0.74f);
          text_s(tx_r-w_mn-w_sp-w_mx,cy+10.0f,mx_b,0x00d9a441,0.74f);

          const float bx=IX+164.0f, by=cy+49.0f, bw=IW-176.0f, bh=10.0f;
          rect(bx,by,bw,bh,0x00030705,0.96f);
          rect(bx,by,bw,1.0f,0x001a7a38,0.65f);
          float f0=(wx_dmin[i]-gmin)/gspan, f1=(wx_dmax[i]-gmin)/gspan;
          if(f0<0.0f) f0=0.0f; if(f1>1.0f) f1=1.0f;
          if(f1-f0<0.06f){ f1=f0+0.06f; if(f1>1.0f){ f1=1.0f; f0=0.94f; } }
          int nseg=12;
          float st=bw/(float)nseg;
          for(int s=0;s<nseg;s++){
            float sf=((float)s+0.5f)/(float)nseg;
            if(sf>=f0 && sf<=f1){
              rect(bx+(float)s*st+1.0f,by+2.0f,st-2.0f,bh-4.0f,lerp_col(0x0045d9e0,0x00d9a441,sf),0.94f);
            } else {
              rect(bx+(float)s*st+1.0f,by+3.0f,st-2.0f,bh-6.0f,0x000b1d13,0.75f);
            }
          }
        }
      } else {
        for(int i=0;i<3;i++){
          float cy=py+48.0f+(float)i*86.0f, ch=78.0f;
          rect(IX,cy,IW,ch,0x0007120c,0.78f);
          rect(IX,cy,4.0f,ch,0x001a7a38,0.65f);
          text_s(IX+14.0f,cy+12.0f,"--",0x001a7a38,0.78f);
          text_s(IX+14.0f,cy+44.0f,"等待预报",0x001a7a38,0.66f);
          text_s(IXE-68.0f,cy+24.0f,"-- / --",0x001a7a38,0.70f);
        }
      }
    }

    #undef WX_PANEL
    #undef WX_DASH
    #undef WX_DOTS
    #undef WX_BAR
  }

  /* ===== 概览页左右栏：赛博朋克 / CRT 复古遥测终端 ===== */
  {
    #define OV_PANEL(px,py,pw,ph) do { \
      float _x=(px), _y=(py), _w=(pw), _h=(ph); \
      rect(_x,_y,_w,_h,0x00050b08,0.92f); \
      rect(_x,_y,_w,2.0f,0x001a7a38,0.85f); \
      rect(_x,_y+_h-2.0f,_w,2.0f,0x001a7a38,0.85f); \
      rect(_x,_y,2.0f,_h,0x001a7a38,0.85f); \
      rect(_x+_w-2.0f,_y,2.0f,_h,0x0045d9e0,0.65f); \
      rect(_x+4.0f,_y+4.0f,_w-8.0f,1.0f,0x001a7a38,0.35f); \
      rect(_x+4.0f,_y+_h-5.0f,_w-8.0f,1.0f,0x001a7a38,0.35f); \
      rect(_x+4.0f,_y+4.0f,1.0f,_h-8.0f,0x001a7a38,0.35f); \
      rect(_x+_w-5.0f,_y+4.0f,1.0f,_h-8.0f,0x0045d9e0,0.28f); \
      rect(_x,_y,20.0f,3.5f,0x0033ff66,0.95f); rect(_x,_y,3.5f,20.0f,0x0033ff66,0.95f); \
      rect(_x+_w-20.0f,_y,20.0f,3.5f,0x0045d9e0,0.95f); rect(_x+_w-3.5f,_y,3.5f,20.0f,0x0045d9e0,0.95f); \
      rect(_x,_y+_h-3.5f,20.0f,3.5f,0x0045d9e0,0.95f); rect(_x,_y+_h-20.0f,3.5f,20.0f,0x0045d9e0,0.95f); \
      rect(_x+_w-20.0f,_y+_h-3.5f,20.0f,3.5f,0x0033ff66,0.95f); rect(_x+_w-3.5f,_y+_h-20.0f,3.5f,20.0f,0x0033ff66,0.95f); \
    } while(0)

    #define OV_DASH(dx0,dx1,dy) do { \
      for(float _dx=(dx0); _dx<(dx1)-4.0f; _dx+=11.0f) \
        rect(_dx,(dy),6.0f,2.0f,0x001a7a38,0.75f); \
    } while(0)

    #define OV_DOTS(dx0,dx1,dy) do { \
      for(float _dx=(dx0); _dx<(dx1)-2.0f; _dx+=8.0f) \
        rect(_dx,(dy),2.5f,2.0f,0x001a7a38,0.52f); \
    } while(0)

    #define OV_BAR(bx,by,bw,bh,nseg,frac_expr) do { \
      float _bx=(bx), _by=(by), _bw=(bw), _bh=(bh), _fr=(frac_expr); \
      int _ns=(nseg); \
      if(_fr<0.0f) _fr=0.0f; if(_fr>1.0f) _fr=1.0f; \
      rect(_bx-3.0f,_by-2.0f,_bw+6.0f,_bh+4.0f,0x001a7a38,0.75f); \
      rect(_bx-1.5f,_by-0.5f,_bw+3.0f,_bh+1.0f,0x00040906,1.0f); \
      float _st=_bw/(float)_ns; \
      for(int _s=0;_s<_ns;_s++){ \
        float _sf=(float)(_s+1)/(float)_ns; \
        float _sx=_bx+(float)_s*_st+1.2f, _sw=_st-2.4f; \
        if(_sw<1.5f) _sw=1.5f; \
        if(_fr>0.005f && ((float)_s/(float)_ns)<_fr){ \
          unsigned int _lc=heat(_sf*0.90f); \
          rect(_sx,_by,_sw,_bh,_lc,0.95f); \
          rect(_sx,_by+3.0f,_sw,(_bh>7.0f)?(_bh-6.0f):2.0f,0x00e6fff0,0.26f); \
        } else { \
          rect(_sx,_by+1.5f,_sw,_bh-3.0f,0x000b1d13,0.88f); \
        } \
      } \
    } while(0)

    char ob[160];
    float pulse=0.5f+0.5f*sinf((float)(nowms()%62831L)*0.005f);

    /* ---- CRT 底板与扫描线（严格避开中间天气 x=632..1036 与右侧频谱 x>=1738）---- */
    rect(24.0f,64.0f,592.0f,1402.0f,0x00040806,1.0f);
    rect(1044.0f,64.0f,688.0f,1402.0f,0x00040806,1.0f);
    for(float sy=72.0f;sy<1464.0f;sy+=14.0f){
      rect(26.0f,sy,588.0f,2.0f,0x0008160f,0.38f);
      rect(1046.0f,sy,684.0f,2.0f,0x0008160f,0.38f);
    }

    /* ==================== 左栏 (x=26..614, w=588) ==================== */
    {
      const float LX=26.0f, LW_C=588.0f, RXE=LX+LW_C;

      /* ---- 左栏顶遥测条 (y=68..112) ---- */
      {
        rect(LX,68.0f,LW_C,44.0f,0x0007120c,0.95f);
        rect(LX,68.0f,LW_C,2.0f,0x001a7a38,0.9f);
        rect(LX,110.0f,LW_C,2.0f,0x0045d9e0,0.65f);
        rect(LX,68.0f,14.0f,4.0f,0x0045d9e0,1.0f); rect(LX,68.0f,4.0f,16.0f,0x0045d9e0,1.0f);
        rect(RXE-14.0f,68.0f,14.0f,4.0f,0x0045d9e0,1.0f); rect(RXE-4.0f,68.0f,4.0f,16.0f,0x0045d9e0,1.0f);

        float led_a=0.55f+0.45f*pulse;
        rect(LX+14.0f,81.0f,14.0f,16.0f,0x0033ff66,led_a);
        rect(LX+17.0f,84.0f,8.0f,10.0f,0x00e6fff0,led_a*0.55f);
        text_s(LX+38.0f,79.0f,"SYS-LINK // LATTE-00",0x0045d9e0,0.82f);

        snprintf(ob,sizeof ob,"L %.2f",loadv[0]);
        float tw=txt_w(ob,0.78f);
        text_s(RXE-14.0f-tw,80.0f,ob,0x0033ff66,0.78f);
      }

      /* ---- 1. CPU 面板 (y=120..350, h=230) ---- */
      {
        const float py=120.0f, ph=230.0f;
        OV_PANEL(LX,py,LW_C,ph);
        text_s(LX+16.0f,py+9.0f,"CPU // 4-CORE MATRIX",0x0045d9e0,0.80f);

        int cnt_c=(ncpu<4)?ncpu:4;
        double csum=0.0;
        for(int i=0;i<cnt_c;i++) csum+=cpu_pct[i];
        float cavg=(cnt_c>0)?(float)(csum/(double)cnt_c):0.0f;

        snprintf(ob,sizeof ob,"%dC ACTIVE",cnt_c);
        float rw=txt_w(ob,0.72f);
        text_s(RXE-16.0f-rw,py+11.0f,ob,0x001a7a38,0.72f);
        OV_DASH(LX+14.0f,RXE-14.0f,py+38.0f);

        /* 左侧视觉锚点：总占用环形仪表 */
        rect(LX+14.0f,py+48.0f,144.0f,168.0f,0x0007120c,0.9f);
        rect(LX+14.0f,py+48.0f,144.0f,1.5f,0x001a7a38,0.6f);
        rect(LX+14.0f,py+214.5f,144.0f,1.5f,0x001a7a38,0.6f);
        float acx=LX+86.0f, acy=py+132.0f;
        ring(acx,acy,52.0f,3.0f,0x001a7a38,0.55f);
        ring(acx,acy,45.0f,3.5f,heat(cavg/100.0f),0.88f);
        text_s(LX+24.0f,py+54.0f,"AVG",0x001a7a38,0.66f);

        snprintf(ob,sizeof ob,"%2.0f%%",cavg);
        float asc=(cavg>=99.5f)?1.08f:1.22f;
        float aw=txt_w(ob,asc);
        text_s(acx-aw*0.5f,acy-16.0f*asc,ob,heat(cavg/100.0f),asc);

        /* 右侧 4 核分段灯管 */
        for(int i=0;i<ncpu && i<4;i++){
          float ry=py+52.0f+(float)i*41.0f;
          float pct=(float)cpu_pct[i];
          unsigned int cc=heat(pct/100.0f);
          snprintf(ob,sizeof ob,"C%d",i);
          text_s(LX+172.0f,ry+5.0f,ob,0x001a7a38,0.78f);
          snprintf(ob,sizeof ob,"%5.1f%%",pct);
          text_s(LX+214.0f,ry+5.0f,ob,cc,0.78f);
          OV_BAR(LX+312.0f,ry+8.0f,258.0f,16.0f,18,pct/100.0f);
        }
      }

      /* ---- 2. GPU 面板 (y=360..582, h=222) ---- */
      {
        const float py=360.0f, ph=222.0f;
        OV_PANEL(LX,py,LW_C,ph);
        text_s(LX+16.0f,py+9.0f,"GPU // GEN8 ENGINE",0x0045d9e0,0.80f);

        snprintf(ob,sizeof ob,"%d / %d MHz",gpu_freq,gpu_max);
        float rw=txt_w(ob,0.74f);
        text_s(RXE-16.0f-rw,py+10.0f,ob,0x00d9a441,0.74f);
        OV_DASH(LX+14.0f,RXE-14.0f,py+38.0f);

        text_s(LX+16.0f,py+49.0f,"UTIL",0x001a7a38,0.74f);
        snprintf(ob,sizeof ob,"%3d%%",gpu_util);
        text_s(LX+84.0f,py+47.0f,ob,heat((float)gpu_util/100.0f),0.86f);
        OV_BAR(LX+162.0f,py+51.0f,408.0f,16.0f,24,(float)gpu_util/100.0f);

        int gn; double gh[HISTN];
        pthread_mutex_lock(&srv_lk);
        gn=gpu_hn; memcpy(gh,gpu_hist,sizeof(gh));
        pthread_mutex_unlock(&srv_lk);
        double gcur=0.0, gpeak=0.0;
        for(int i=0;i<gn;i++) if(gh[i]>gpeak) gpeak=gh[i];
        if(gn>0) gcur=gh[gn-1];

        snprintf(ob,sizeof ob,"NOW %2.0f%%   MAX %2.0f%%",gcur,gpeak);
        text_s(LX+16.0f,py+82.0f,ob,0x0045d9e0,0.72f);
        snprintf(ob,sizeof ob,"TRACE // %02d",gn);
        float tw=txt_w(ob,0.68f);
        text_s(RXE-16.0f-tw,py+83.0f,ob,0x001a7a38,0.68f);

        /* 分段柱状历史图 */
        float gx=LX+16.0f, gy=py+112.0f, gw=556.0f, gh_box=96.0f;
        rect(gx,gy,gw,gh_box,0x00030705,0.95f);
        OV_DOTS(gx+4.0f,gx+gw-4.0f,gy+gh_box*0.5f);
        OV_DOTS(gx+4.0f,gx+gw-4.0f,gy+4.0f);

        int w=36;
        float col_step=gw/(float)w;
        for(int i=0;i<w && i<gn;i++){
          int idx=(gn<w)?i:(gn-w+i);
          float val=(float)(gh[idx]/100.0);
          if(val<0.0f) val=0.0f; if(val>1.0f) val=1.0f;
          int nseg=(int)(val*12.0f+0.5f);
          if(val>0.01f && nseg<1) nseg=1;
          if(nseg>12) nseg=12;
          float cx=gx+(float)i*col_step+2.0f;
          float cw=col_step-4.0f;
          for(int s=0;s<12;s++){
            float sy=gy+gh_box-8.0f-(float)s*7.0f;
            if(s<nseg){
              unsigned int cc=heat((float)(s+1)/12.0f);
              rect(cx,sy,cw,5.0f,cc,0.92f);
            } else {
              rect(cx,sy,cw,5.0f,0x00091610,0.45f);
            }
          }
        }
      }

      /* ---- 3. 内存 / 存储 面板 (y=592..772, h=180) ---- */
      {
        const float py=592.0f, ph=180.0f;
        OV_PANEL(LX,py,LW_C,ph);
        text_s(LX+16.0f,py+9.0f,"MEM & STORAGE // ALLOC",0x0045d9e0,0.80f);
        int mpct=(mem_t>0.0)?(int)(mem_u/mem_t*100.0+0.5):0;
        snprintf(ob,sizeof ob,"RAM %d%%",mpct);
        float rw=txt_w(ob,0.74f);
        text_s(RXE-16.0f-rw,py+10.0f,ob,heat((float)mpct/100.0f),0.74f);
        OV_DASH(LX+14.0f,RXE-14.0f,py+38.0f);

        /* MEM */
        text_s(LX+16.0f,py+51.0f,"MEM",0x001a7a38,0.76f);
        snprintf(ob,sizeof ob,"%5.0f/%5.0f MB",mem_u,mem_t);
        text_s(LX+84.0f,py+51.0f,ob,0x0033ff66,0.76f);
        OV_BAR(LX+312.0f,py+54.0f,258.0f,16.0f,18,(float)(mem_t>0.0?mem_u/mem_t:0.0));

        /* SWAP */
        text_s(LX+16.0f,py+93.0f,"SWAP",0x001a7a38,0.76f);
        snprintf(ob,sizeof ob,"%5.0f/%5.0f MB",swp_u,swp_t);
        text_s(LX+84.0f,py+93.0f,ob,0x00d9a441,0.76f);
        OV_BAR(LX+312.0f,py+96.0f,258.0f,16.0f,18,(float)(swp_t>0.0?swp_u/swp_t:0.0));

        /* DISK */
        text_s(LX+16.0f,py+135.0f,"DISK",0x001a7a38,0.76f);
        snprintf(ob,sizeof ob,"%5.1f/%5.1f GB",dk_u,dk_t);
        text_s(LX+84.0f,py+135.0f,ob,0x0045d9e0,0.76f);
        OV_BAR(LX+312.0f,py+138.0f,258.0f,16.0f,18,(float)(dk_t>0.0?dk_u/dk_t:0.0));
      }

      /* ---- 4. 系统 面板 (y=782..948, h=166) ---- */
      {
        const float py=782.0f, ph=166.0f;
        OV_PANEL(LX,py,LW_C,ph);
        text_s(LX+16.0f,py+9.0f,"SYS // KERNEL & IO",0x0045d9e0,0.80f);
        int up=(int)up_s;
        snprintf(ob,sizeof ob,"UP %dd %02dh%02dm",up/86400,(up%86400)/3600,(up%3600)/60);
        float rw=txt_w(ob,0.72f);
        text_s(RXE-16.0f-rw,py+11.0f,ob,0x0033ff66,0.72f);
        OV_DASH(LX+14.0f,RXE-14.0f,py+38.0f);

        text_s(LX+16.0f,py+49.0f,"KERNEL",0x001a7a38,0.74f);
        text_s(LX+124.0f,py+48.0f,"7.2.0 (latte)",0x0033ff66,0.78f);

        text_s(LX+16.0f,py+88.0f,"VOL",0x001a7a38,0.74f);
        snprintf(ob,sizeof ob,"%3d%%",vol);
        text_s(LX+84.0f,py+87.0f,ob,0x0033ff66,0.78f);
        OV_BAR(LX+188.0f,py+90.0f,382.0f,15.0f,22,(float)vol/100.0f);

        text_s(LX+16.0f,py+126.0f,"BL",0x001a7a38,0.74f);
        snprintf(ob,sizeof ob,"%3d/255",bl);
        text_s(LX+84.0f,py+125.0f,ob,0x00d9a441,0.78f);
        OV_BAR(LX+188.0f,py+128.0f,382.0f,15.0f,22,(float)bl/255.0f);
      }

      /* ---- 5. NAS 面板 (y=958..1464, h=506) ---- */
      {
        const float py=958.0f, ph=506.0f;
        OV_PANEL(LX,py,LW_C,ph);
        pthread_mutex_lock(&srv_lk);
        double nld=srvs[3].load; int nmp=srvs[3].mempct,ntp=srvs[3].ntemp,nok=srvs[3].have_stat;
        double nrx=srvs[3].nrx,ntx=srvs[3].ntx,crx=srvs[3].cum_rx,ctx=srvs[3].cum_tx;
        double d1t=srvs[3].d1t,d1u=srvs[3].d1u,d2t=srvs[3].d2t,d2u=srvs[3].d2u;
        pthread_mutex_unlock(&srv_lk);

        text_s(LX+16.0f,py+9.0f,"NAS // HERO710",0x0045d9e0,0.82f);
        const char*ntag=nok?"[LINK OK]":"[NO STAT]";
        float rw=txt_w(ntag,0.74f);
        text_s(RXE-16.0f-rw,py+11.0f,ntag,nok?0x0033ff66:0x00d9a441,0.74f);
        OV_DASH(LX+14.0f,RXE-14.0f,py+40.0f);

        /* 3 个状态卡片：负载 / 内存 / 温度 */
        float tw=178.0f;
        for(int k=0;k<3;k++){
          float tx0=LX+16.0f+(float)k*(tw+11.0f), ty0=py+52.0f;
          rect(tx0,ty0,tw,76.0f,0x0007120c,0.92f);
          rect(tx0,ty0,tw,2.0f,0x001a7a38,0.7f);
          rect(tx0,ty0+74.0f,tw,2.0f,0x001a7a38,0.7f);
          if(k==0){
            text_s(tx0+12.0f,ty0+8.0f,"LOAD",0x001a7a38,0.68f);
            if(nok) snprintf(ob,sizeof ob,"L%.2f",nld); else snprintf(ob,sizeof ob,"--");
            text_s(tx0+12.0f,ty0+32.0f,ob,nok?0x0033ff66:0x001a7a38,1.02f);
          } else if(k==1){
            text_s(tx0+12.0f,ty0+8.0f,"MEM",0x001a7a38,0.68f);
            if(nok) snprintf(ob,sizeof ob,"%d%%",nmp); else snprintf(ob,sizeof ob,"--");
            text_s(tx0+12.0f,ty0+32.0f,ob,nok?heat((float)nmp/100.0f):0x001a7a38,1.02f);
          } else {
            text_s(tx0+12.0f,ty0+8.0f,"TEMP",0x001a7a38,0.68f);
            snprintf(ob,sizeof ob,"%d°C",ntp);
            text_s(tx0+12.0f,ty0+32.0f,ob,(ntp>=0)?heat((float)(ntp-25)/50.0f):0x001a7a38,1.02f);
          }
        }

        OV_DOTS(LX+16.0f,RXE-16.0f,py+144.0f);
        text_s(LX+16.0f,py+154.0f,"VOLUMES // STORAGE ARRAYS",0x001a7a38,0.70f);

        /* /fs */
        text_s(LX+16.0f,py+184.0f,"/fs",0x0045d9e0,0.80f);
        snprintf(ob,sizeof ob,"%.1f / %.1f T",d1u,d1t);
        text_s(LX+110.0f,py+184.0f,ob,0x0033ff66,0.80f);
        OV_BAR(LX+294.0f,py+188.0f,276.0f,16.0f,18,(float)(d1t>0.0?d1u/d1t:0.0));

        /* /vol1 */
        text_s(LX+16.0f,py+228.0f,"/vol1",0x0045d9e0,0.80f);
        snprintf(ob,sizeof ob,"%.1f / %.1f T",d2u,d2t);
        text_s(LX+110.0f,py+228.0f,ob,0x0033ff66,0.80f);
        OV_BAR(LX+294.0f,py+232.0f,276.0f,16.0f,18,(float)(d2t>0.0?d2u/d2t:0.0));

        OV_DASH(LX+16.0f,RXE-16.0f,py+272.0f);
        text_s(LX+16.0f,py+286.0f,"THROUGHPUT // ETH-LINK",0x001a7a38,0.70f);

        /* 下行 / 上行 */
        text_s(LX+16.0f,py+322.0f,"▼ 下行",0x0045d9e0,0.78f);
        snprintf(ob,sizeof ob,"%6.2f MB/s",nrx);
        text_s(LX+124.0f,py+321.0f,ob,0x0045d9e0,0.88f);
        OV_BAR(LX+312.0f,py+325.0f,258.0f,16.0f,18,(float)(nrx/120.0));

        text_s(LX+16.0f,py+370.0f,"▲ 上行",0x00d9a441,0.78f);
        snprintf(ob,sizeof ob,"%6.2f MB/s",ntx);
        text_s(LX+124.0f,py+369.0f,ob,0x00d9a441,0.88f);
        OV_BAR(LX+312.0f,py+373.0f,258.0f,16.0f,18,(float)(ntx/120.0));

        OV_DOTS(LX+16.0f,RXE-16.0f,py+418.0f);

        /* 累计流量 */
        text_s(LX+16.0f,py+442.0f,"累计",0x001a7a38,0.76f);
        snprintf(ob,sizeof ob,"▼ %.2f GB",crx/1073741824.0);
        text_s(LX+110.0f,py+440.0f,ob,0x0045d9e0,0.84f);
        snprintf(ob,sizeof ob,"▲ %.2f GB",ctx/1073741824.0);
        float cw2=txt_w(ob,0.84f);
        text_s(RXE-18.0f-cw2,py+440.0f,ob,0x00d9a441,0.84f);
      }
    }

    /* ==================== 右栏 (x=1046..1730, w=684) ==================== */
    {
      const float RX=1046.0f, RW_C=684.0f, RXE=RX+RW_C;

      /* ---- 右栏顶遥测条 (y=68..112) ---- */
      {
        rect(RX,68.0f,RW_C,44.0f,0x0007120c,0.95f);
        rect(RX,68.0f,RW_C,2.0f,0x001a7a38,0.9f);
        rect(RX,110.0f,RW_C,2.0f,0x0045d9e0,0.65f);
        rect(RX,68.0f,14.0f,4.0f,0x0045d9e0,1.0f); rect(RX,68.0f,4.0f,16.0f,0x0045d9e0,1.0f);
        rect(RXE-14.0f,68.0f,14.0f,4.0f,0x0045d9e0,1.0f); rect(RXE-4.0f,68.0f,4.0f,16.0f,0x0045d9e0,1.0f);

        float led_a=0.55f+0.45f*pulse;
        rect(RX+14.0f,81.0f,14.0f,16.0f,0x0045d9e0,led_a);
        rect(RX+17.0f,84.0f,8.0f,10.0f,0x00e6fff0,led_a*0.55f);
        text_s(RX+38.0f,79.0f,"TELEMETRY // ENV · PWR · NET",0x0045d9e0,0.82f);

        snprintf(ob,sizeof ob,"SOC %d°C // BAT %d%%",t_soc,soc_pct);
        float tw=txt_w(ob,0.76f);
        text_s(RXE-14.0f-tw,80.0f,ob,0x0033ff66,0.76f);
      }

      /* ---- 1A. 温度面板 (x=1046..1326, w=280, y=120..314, h=194) ---- */
      {
        const float px=RX, pw=280.0f, py=120.0f, ph=194.0f;
        OV_PANEL(px,py,pw,ph);
        text_s(px+14.0f,py+9.0f,"THERMAL // °C",0x0045d9e0,0.76f);
        const char*tstate=(t_soc>=75)?"[HOT]":((t_soc>=58)?"[WARM]":"[NOM]");
        unsigned int tscol=(t_soc>=75)?0x00e0553c:((t_soc>=58)?0x00d9a441:0x0033ff66);
        float rw=txt_w(tstate,0.70f);
        text_s(px+pw-14.0f-rw,py+11.0f,tstate,tscol,0.70f);
        OV_DASH(px+14.0f,px+pw-14.0f,py+38.0f);

        /* 视觉锚点：SoC 大字温度 */
        text_s(px+16.0f,py+54.0f,"SOC",0x001a7a38,0.74f);
        snprintf(ob,sizeof ob,"%d°C",t_soc);
        text_s(px+90.0f,py+46.0f,ob,heat((float)(t_soc-30)/55.0f),1.48f);

        OV_DOTS(px+16.0f,px+pw-16.0f,py+102.0f);

        text_s(px+16.0f,py+114.0f,"PNIT",0x001a7a38,0.72f);
        snprintf(ob,sizeof ob,"%2d°C",t_pnit);
        text_s(px+82.0f,py+114.0f,ob,heat((float)(t_pnit-25)/55.0f),0.76f);
        OV_BAR(px+156.0f,py+117.0f,108.0f,14.0f,10,(float)(t_pnit-20)/60.0f);

        text_s(px+16.0f,py+152.0f,"BAT",0x001a7a38,0.72f);
        snprintf(ob,sizeof ob,"%2d°C",t_bat);
        text_s(px+82.0f,py+152.0f,ob,heat((float)(t_bat-20)/35.0f),0.76f);
        OV_BAR(px+156.0f,py+155.0f,108.0f,14.0f,10,(float)(t_bat-15)/40.0f);
      }

      /* ---- 1B. 网络面板 (x=1338..1730, w=392, y=120..314, h=194) ---- */
      {
        const float px=1338.0f, pw=392.0f, py=120.0f, ph=194.0f;
        OV_PANEL(px,py,pw,ph);
        text_s(px+14.0f,py+9.0f,"NET-LINK // WLAN",0x0045d9e0,0.76f);
        float rw=txt_w("[LIVE]",0.70f);
        text_s(px+pw-14.0f-rw,py+11.0f,"[LIVE]",0x0033ff66,0.70f);
        OV_DASH(px+14.0f,px+pw-14.0f,py+38.0f);

        text_s(px+16.0f,py+52.0f,"▼ 下行",0x0045d9e0,0.74f);
        snprintf(ob,sizeof ob,"%6.2f MB/s",rxr);
        text_s(px+108.0f,py+50.0f,ob,0x0033ff66,0.82f);
        OV_BAR(px+268.0f,py+55.0f,108.0f,14.0f,10,(float)(rxr/20.0));

        text_s(px+16.0f,py+96.0f,"▲ 上行",0x00d9a441,0.74f);
        snprintf(ob,sizeof ob,"%6.2f MB/s",txr);
        text_s(px+108.0f,py+94.0f,ob,0x0033ff66,0.82f);
        OV_BAR(px+268.0f,py+99.0f,108.0f,14.0f,10,(float)(txr/20.0));

        OV_DOTS(px+16.0f,px+pw-16.0f,py+136.0f);

        text_s(px+16.0f,py+152.0f,"累计",0x001a7a38,0.72f);
        snprintf(ob,sizeof ob,"▼ %.2fG",cum_rx_t/1073741824.0);
        text_s(px+92.0f,py+150.0f,ob,0x0045d9e0,0.78f);
        snprintf(ob,sizeof ob,"▲ %.2fG",cum_tx_t/1073741824.0);
        float tw=txt_w(ob,0.78f);
        text_s(px+pw-16.0f-tw,py+150.0f,ob,0x00d9a441,0.78f);
      }

      /* ---- 2. 电池面板 (y=326..616, h=290) ---- */
      {
        const float py=326.0f, ph=290.0f;
        OV_PANEL(RX,py,RW_C,ph);
        text_s(RX+16.0f,py+9.0f,"POWER // COULOMB-CELL",0x0045d9e0,0.80f);

        const char*pstr=chg_online?"⚡ 已接电源":"○ 未接电源";
        float rw=txt_w(pstr,0.76f);
        text_s(RXE-16.0f-rw,py+10.0f,pstr,chg_online?0x0066ff88:0x001a7a38,0.76f);
        OV_DASH(RX+14.0f,RXE-14.0f,py+38.0f);

        const char*stxt=(bat_mode==1)?"充电中":((bat_mode==2)?"接电待机":"放电中");
        unsigned int scol=(bat_mode==1)?0x0066ff88:((bat_mode==2)?0x0045d9e0:0x00d9a441);

        /* 视觉锚点：大号电量百分比 */
        snprintf(ob,sizeof ob,"%d%%",soc_pct);
        text_s(RX+18.0f,py+48.0f,ob,scol,1.72f);

        /* 状态与分段电芯条 */
        text_s(RX+154.0f,py+50.0f,stxt,scol,0.86f);
        if(bat_eta[0]){
          float ew=txt_w(bat_eta,0.76f);
          text_s(RXE-18.0f-ew,py+52.0f,bat_eta,0x00d9a441,0.76f);
        }
        OV_BAR(RX+154.0f,py+84.0f,512.0f,18.0f,24,(float)soc_pct/100.0f);

        /* 电压 / 功率 / 电量计交叉验证 */
        snprintf(ob,sizeof ob,"%.2fV   %.2fW",bat_volt,bat_pwr);
        text_s(RX+18.0f,py+118.0f,ob,0x0033ff66,0.80f);

        {
          long ua2=0; rl("/sys/class/power_supply/bq27520-0/current_now",&ua2);
          if(labs(ua2)<250000)
            snprintf(ob,sizeof ob,"电压 %d%%   电量计 %d%%",volt_pct,bat);
          else
            snprintf(ob,sizeof ob,"负载(%d%%)  电量计 %d%%",volt_pct,bat);
          float vw=txt_w(ob,0.74f);
          text_s(RXE-18.0f-vw,py+119.0f,ob,0x0045d9e0,0.74f);
        }

        OV_DOTS(RX+16.0f,RXE-16.0f,py+152.0f);

        /* 电池历史曲线 */
        int bn; double bh[BHIST]; int bs[BHIST];
        pthread_mutex_lock(&srv_lk);
        bn=bat_n; memcpy(bh,bat_hist,sizeof(bh)); memcpy(bs,bat_state,sizeof(bs));
        pthread_mutex_unlock(&srv_lk);

        text_s(RX+18.0f,py+162.0f,"CHARGE / DISCHARGE CURVE",0x001a7a38,0.68f);
        snprintf(ob,sizeof ob,"%03d SAMPLES",bn);
        float bw2=txt_w(ob,0.68f);
        text_s(RXE-18.0f-bw2,py+162.0f,ob,0x001a7a38,0.68f);

        float gx=RX+18.0f, gy=py+188.0f, gw=648.0f, gh=86.0f;
        rect(gx,gy,gw,gh,0x00030705,0.95f);
        OV_DOTS(gx+4.0f,gx+gw-4.0f,gy+gh*0.5f);
        OV_DOTS(gx+4.0f,gx+gw-4.0f,gy+4.0f);

        int w=48;
        float col_step=gw/(float)w;
        for(int i=0;i<w && i<bn;i++){
          int idx=(bn<w)?i:(bn-w+i);
          float frac=(float)(bh[idx]/100.0);
          if(frac<0.0f) frac=0.0f; if(frac>1.0f) frac=1.0f;
          unsigned int cc=(bs[idx]==1)?0x0066ff88:((bs[idx]==2)?0x0045d9e0:0x00d9a441);
          int nseg=(int)(frac*11.0f+0.5f);
          if(frac>0.01f && nseg<1) nseg=1;
          if(nseg>11) nseg=11;
          float cx=gx+(float)i*col_step+1.5f, cw=col_step-3.0f;
          for(int s=0;s<11;s++){
            float sy=gy+gh-8.0f-(float)s*7.0f;
            if(s<nseg){
              rect(cx,sy,cw,4.5f,cc,(s==nseg-1)?1.0f:0.78f);
            }
          }
          if(nseg>0){
            float top_y=gy+gh-8.0f-(float)(nseg-1)*7.0f;
            rect(cx,top_y,cw,3.0f,0x00e6fff0,0.75f);
          }
        }
      }

      /* ---- 3. 服务面板 (y=628..824, h=196) ---- */
      {
        const float py=628.0f, ph=196.0f;
        OV_PANEL(RX,py,RW_C,ph);
        int on_cnt=0;
        for(int i=0;i<6;i++) if(svc_on[i]) on_cnt++;

        text_s(RX+16.0f,py+9.0f,"DAEMONS // SYSTEMD",0x0045d9e0,0.80f);
        snprintf(ob,sizeof ob,"%d / 6 ACTIVE",on_cnt);
        float rw=txt_w(ob,0.74f);
        text_s(RXE-16.0f-rw,py+10.0f,ob,(on_cnt==6)?0x0033ff66:0x00d9a441,0.74f);
        OV_DASH(RX+14.0f,RXE-14.0f,py+38.0f);

        for(int i=0;i<6;i++){
          int ci=i%2, ri=i/2;
          float cx=RX+16.0f+(float)ci*330.0f, cy=py+48.0f+(float)ri*47.0f;
          float cw=322.0f, ch=41.0f;
          int on=svc_on[i];
          rect(cx,cy,cw,ch,on?0x0007160d:0x00160807,0.95f);
          rect(cx,cy,4.0f,ch,on?0x0033ff66:0x00e0553c,1.0f);
          text_s(cx+12.0f,cy+3.0f,svc_cn[i],on?0x0033ff66:0x00e0553c,0.72f);
          text_s(cx+12.0f,cy+23.0f,svcs[i],0x001a7a38,0.52f);
          const char*stag=on?"● RUN":"○ OFF";
          float sw=txt_w(stag,0.70f);
          text_s(cx+cw-10.0f-sw,cy+10.0f,stag,on?0x0033ff66:0x00e0553c,0.70f);
        }
      }

      /* ---- 4. 进程 TOP 面板 (y=836..1144, h=308) ---- */
      {
        const float py=836.0f, ph=308.0f;
        OV_PANEL(RX,py,RW_C,ph);
        int tn; char tc[6][64]; float tcpu[6]; int tmem[6];
        pthread_mutex_lock(&srv_lk);
        tn=top_n; memcpy(tc,top_txt,sizeof(tc));
        memcpy(tcpu,top_cpu,sizeof(tcpu)); memcpy(tmem,top_mem,sizeof(tmem));
        pthread_mutex_unlock(&srv_lk);

        text_s(RX+16.0f,py+9.0f,"PROC TOP // SCHEDULER",0x0045d9e0,0.80f);
        snprintf(ob,sizeof ob,"TOP %02d",tn);
        float rw=txt_w(ob,0.74f);
        text_s(RXE-16.0f-rw,py+10.0f,ob,0x00d9a441,0.74f);
        OV_DASH(RX+14.0f,RXE-14.0f,py+38.0f);

        text_s(RX+18.0f,py+45.0f,"#",0x001a7a38,0.66f);
        text_s(RX+58.0f,py+45.0f,"PROCESS",0x001a7a38,0.66f);
        text_s(RX+314.0f,py+45.0f,"CPU%",0x001a7a38,0.66f);
        text_s(RX+416.0f,py+45.0f,"LOAD",0x001a7a38,0.66f);
        float mrw=txt_w("RSS",0.66f);
        text_s(RXE-18.0f-mrw,py+45.0f,"RSS",0x001a7a38,0.66f);

        for(int i=0;i<tn && i<6;i++){
          float ry=py+70.0f+(float)i*38.0f;
          rect(RX+14.0f,ry,RW_C-28.0f,32.0f,(i%2)?0x0007100b:0x00050b08,0.92f);

          snprintf(ob,sizeof ob,"%02d",i+1);
          text_s(RX+18.0f,ry+5.0f,ob,0x001a7a38,0.74f);

          /* UTF-8 安全截断进程名 */
          char nb[64]; int bi=0;
          const unsigned char*sp=(const unsigned char*)tc[i];
          float cw=0.0f, sc_n=0.76f, max_nw=236.0f;
          nb[0]=0;
          while(*sp && bi<(int)sizeof(nb)-5){
            int clen=1; float adv=14.0f*sc_n;
            if(*sp>=0xF0){ clen=4; adv=28.0f*sc_n; }
            else if(*sp>=0xE0){ clen=3; adv=28.0f*sc_n; }
            else if(*sp>=0xC0){ clen=2; adv=14.0f*sc_n; }
            int ok=1;
            for(int c=1;c<clen;c++) if(!sp[c]){ ok=0; break; }
            if(!ok) break;
            if(cw+adv>max_nw){ nb[bi++]='.'; nb[bi++]='.'; nb[bi]=0; break; }
            for(int c=0;c<clen;c++) nb[bi++]=(char)sp[c];
            sp+=clen; cw+=adv; nb[bi]=0;
          }
          text_s(RX+58.0f,ry+5.0f,nb,0x0033ff66,sc_n);

          snprintf(ob,sizeof ob,"%5.1f%%",tcpu[i]);
          text_s(RX+312.0f,ry+5.0f,ob,heat(tcpu[i]/100.0f),0.76f);

          OV_BAR(RX+416.0f,ry+9.0f,164.0f,14.0f,12,tcpu[i]/100.0f);

          snprintf(ob,sizeof ob,"%4dM",tmem[i]);
          float mw=txt_w(ob,0.76f);
          text_s(RXE-18.0f-mw,ry+5.0f,ob,0x0045d9e0,0.76f);
        }
      }

      /* ---- 5. 服务器面板 (y=1156..1464, h=308) ---- */
      {
        const float py=1156.0f, ph=308.0f;
        OV_PANEL(RX,py,RW_C,ph);
        text_s(RX+16.0f,py+9.0f,"REMOTE NODES // TELEMETRY",0x0045d9e0,0.80f);
        float rw=txt_w("3 TARGETS",0.72f);
        text_s(RXE-16.0f-rw,py+11.0f,"3 TARGETS",0x001a7a38,0.72f);
        OV_DASH(RX+14.0f,RXE-14.0f,py+38.0f);

        for(int i=0;i<3;i++){
          pthread_mutex_lock(&srv_lk);
          int up=srvs[i].up, rtt=srvs[i].rtt, sc=srvs[i].score, hs=srvs[i].have_stat;
          double ld=srvs[i].load; int mp=srvs[i].mempct;
          pthread_mutex_unlock(&srv_lk);

          float cy=py+48.0f+(float)i*84.0f, ch=74.0f;
          float cx=RX+16.0f, cw=RW_C-32.0f;

          unsigned int vc, scol_bar;
          char vbuf[24];
          if(up){ snprintf(vbuf,sizeof vbuf,"%5d ms",rtt); vc=0x0033ff66; }
          else if(sc>=5){ snprintf(vbuf,sizeof vbuf,"波动"); vc=0x00d9a441; }
          else if(hs){ snprintf(vbuf,sizeof vbuf,"慢"); vc=0x00d9a441; }
          else { snprintf(vbuf,sizeof vbuf,"超时"); vc=(sc<2?0x00e0553c:0x00d9a441); }
          scol_bar=vc;

          rect(cx,cy,cw,ch,0x0007120c,0.94f);
          rect(cx,cy,4.0f,ch,scol_bar,1.0f);
          rect(cx,cy,cw,1.5f,0x001a7a38,0.5f);
          rect(cx,cy+ch-1.5f,cw,1.5f,0x001a7a38,0.5f);

          /* 第一行：节点名 / RTT / 评分 / 负载 / 状态徽标 */
          text_s(cx+16.0f,cy+9.0f,srvs[i].name,0x0033ff66,0.84f);
          text_s(cx+156.0f,cy+10.0f,vbuf,vc,0.80f);

          snprintf(ob,sizeof ob,"SCR:%d",sc);
          text_s(cx+298.0f,cy+11.0f,ob,(sc>=5)?0x0033ff66:((sc>=2)?0x00d9a441:0x00e0553c),0.74f);

          if(hs && ld>=0.0) snprintf(ob,sizeof ob,"LOAD %.2f",ld);
          else snprintf(ob,sizeof ob,"LOAD --");
          text_s(cx+404.0f,cy+10.0f,ob,hs?0x0045d9e0:0x001a7a38,0.76f);

          const char*st_b=up?"[ONLINE]":(hs?"[WARN]":"[DOWN]");
          float sw=txt_w(st_b,0.70f);
          text_s(cx+cw-12.0f-sw,cy+11.0f,st_b,scol_bar,0.70f);

          /* 第二行：内存百分比 + 22 段 LED 灯管 */
          text_s(cx+16.0f,cy+44.0f,"MEM",0x001a7a38,0.72f);
          if(hs && mp>=0) snprintf(ob,sizeof ob,"%3d%%",mp);
          else snprintf(ob,sizeof ob," --");
          text_s(cx+80.0f,cy+43.0f,ob,(hs&&mp>=0)?heat((float)mp/100.0f):0x001a7a38,0.76f);
          OV_BAR(cx+156.0f,cy+45.0f,482.0f,14.0f,24,(hs&&mp>=0)?((float)mp/100.0f):0.0f);
        }
      }
    }

    #undef OV_PANEL
    #undef OV_DASH
    #undef OV_DOTS
    #undef OV_BAR
  }

  }
  else if(page==1){
    /* ===== 服务与传感器页：CRT 复古遥测终端 ===== */
    #define P1_PANEL(px,py,pw,ph) do { \
      float _x=(px), _y=(py), _w=(pw), _h=(ph); \
      rect(_x,_y,_w,_h,0x00050b08,0.92f); \
      rect(_x,_y,_w,2.0f,0x001a7a38,0.85f); \
      rect(_x,_y+_h-2.0f,_w,2.0f,0x001a7a38,0.85f); \
      rect(_x,_y,2.0f,_h,0x001a7a38,0.85f); \
      rect(_x+_w-2.0f,_y,2.0f,_h,0x0045d9e0,0.65f); \
      rect(_x+4.0f,_y+4.0f,_w-8.0f,1.0f,0x001a7a38,0.35f); \
      rect(_x+4.0f,_y+_h-5.0f,_w-8.0f,1.0f,0x001a7a38,0.35f); \
      rect(_x+4.0f,_y+4.0f,1.0f,_h-8.0f,0x001a7a38,0.35f); \
      rect(_x+_w-5.0f,_y+4.0f,1.0f,_h-8.0f,0x0045d9e0,0.28f); \
      rect(_x,_y,20.0f,3.5f,0x0033ff66,0.95f); rect(_x,_y,3.5f,20.0f,0x0033ff66,0.95f); \
      rect(_x+_w-20.0f,_y,20.0f,3.5f,0x0045d9e0,0.95f); rect(_x+_w-3.5f,_y,3.5f,20.0f,0x0045d9e0,0.95f); \
      rect(_x,_y+_h-3.5f,20.0f,3.5f,0x0045d9e0,0.95f); rect(_x,_y+_h-20.0f,3.5f,20.0f,0x0045d9e0,0.95f); \
      rect(_x+_w-20.0f,_y+_h-3.5f,20.0f,3.5f,0x0033ff66,0.95f); rect(_x+_w-3.5f,_y+_h-20.0f,3.5f,20.0f,0x0033ff66,0.95f); \
    } while(0)

    #define P1_DASH(dx0,dx1,dy) do { \
      for(float _dx=(dx0); _dx<(dx1)-4.0f; _dx+=11.0f) \
        rect(_dx,(dy),6.0f,2.0f,0x001a7a38,0.75f); \
    } while(0)

    #define P1_DOTS(dx0,dx1,dy) do { \
      for(float _dx=(dx0); _dx<(dx1)-2.0f; _dx+=8.0f) \
        rect(_dx,(dy),2.5f,2.0f,0x001a7a38,0.52f); \
    } while(0)

    #define P1_BAR(bx,by,bw,bh,nseg,frac_expr) do { \
      float _bx=(bx), _by=(by), _bw=(bw), _bh=(bh), _fr=(frac_expr); \
      int _ns=(nseg); \
      if(_fr<0.0f) _fr=0.0f; if(_fr>1.0f) _fr=1.0f; \
      rect(_bx-3.0f,_by-2.0f,_bw+6.0f,_bh+4.0f,0x001a7a38,0.75f); \
      rect(_bx-1.5f,_by-0.5f,_bw+3.0f,_bh+1.0f,0x00040906,1.0f); \
      float _st=_bw/(float)_ns; \
      for(int _s=0;_s<_ns;_s++){ \
        float _sf=(float)(_s+1)/(float)_ns; \
        float _sx=_bx+(float)_s*_st+1.2f, _sw=_st-2.4f; \
        if(_sw<1.5f) _sw=1.5f; \
        if(_fr>0.005f && ((float)_s/(float)_ns)<_fr){ \
          unsigned int _lc=heat(_sf*0.90f); \
          rect(_sx,_by,_sw,_bh,_lc,0.95f); \
          rect(_sx,_by+3.0f,_sw,(_bh>7.0f)?(_bh-6.0f):2.0f,0x00e6fff0,0.26f); \
        } else { \
          rect(_sx,_by+1.5f,_sw,_bh-3.0f,0x000b1d13,0.88f); \
        } \
      } \
    } while(0)

    char sb[160];
    float pulse=0.5f+0.5f*sinf((float)(nowms()%62831L)*0.005f);
    int on_cnt=0;
    for(int i=0;i<6;i++) if(svc_on[i]) on_cnt++;

    /* ---- CRT 底板与扫描线（避开右侧频谱区 x>=1738）---- */
    rect(20.0f,64.0f,1712.0f,1404.0f,0x00040806,1.0f);
    for(float sy=72.0f;sy<1464.0f;sy+=14.0f){
      rect(24.0f,sy,1704.0f,2.0f,0x0008160f,0.38f);
    }

    /* ---- 顶遥测条 (y=68..112) ---- */
    {
      rect(24.0f,68.0f,1704.0f,44.0f,0x0007120c,0.95f);
      rect(24.0f,68.0f,1704.0f,2.0f,0x001a7a38,0.9f);
      rect(24.0f,110.0f,1704.0f,2.0f,0x0045d9e0,0.65f);
      rect(24.0f,68.0f,16.0f,4.0f,0x0045d9e0,1.0f); rect(24.0f,68.0f,4.0f,18.0f,0x0045d9e0,1.0f);
      rect(1712.0f,68.0f,16.0f,4.0f,0x0045d9e0,1.0f); rect(1724.0f,68.0f,4.0f,18.0f,0x0045d9e0,1.0f);

      unsigned int lcol=(on_cnt==6)?0x0033ff66:0x00d9a441;
      float led_a=0.55f+0.45f*pulse;
      rect(40.0f,81.0f,16.0f,16.0f,lcol,led_a);
      rect(43.0f,84.0f,10.0f,10.0f,0x00e6fff0,led_a*0.55f);
      text_s(68.0f,79.0f,"SYS-01 // DAEMON & SENSOR TELEMETRY",0x0045d9e0,0.84f);

      snprintf(sb,sizeof sb,"UNITS %d/6 // %.0f FPS // %d dBm",on_cnt,g_fps,wifi_level);
      float rw=txt_w(sb,0.78f);
      text_s(1712.0f-rw,80.0f,sb,0x0033ff66,0.78f);
    }

    /* ==================== 左栏 (x=24..844, w=820) ==================== */
    {
      const float LX=24.0f, LW_P=820.0f, RXE=LX+LW_P;

      /* ---- 1. SYSTEMD 服务详情面板 (y=122..694, h=572) ---- */
      {
        const float py=122.0f, ph=572.0f;
        P1_PANEL(LX,py,LW_P,ph);
        text_s(LX+18.0f,py+9.0f,"DAEMONS // SYSTEMD UNITS",0x0045d9e0,0.82f);
        snprintf(sb,sizeof sb,"[%d / 6 ACTIVE]",on_cnt);
        float rw=txt_w(sb,0.74f);
        text_s(RXE-18.0f-rw,py+10.0f,sb,(on_cnt==6)?0x0033ff66:0x00d9a441,0.74f);
        P1_DASH(LX+16.0f,RXE-16.0f,py+38.0f);

        /* 表头 */
        text_s(LX+24.0f,py+46.0f,"#",0x001a7a38,0.66f);
        text_s(LX+78.0f,py+46.0f,"SERVICE",0x001a7a38,0.66f);
        text_s(LX+280.0f,py+46.0f,"SYSTEMD UNIT",0x001a7a38,0.66f);
        float srw=txt_w("STATE",0.66f);
        text_s(RXE-26.0f-srw,py+46.0f,"STATE",0x001a7a38,0.66f);

        for(int i=0;i<6;i++){
          float cy=py+74.0f+(float)i*81.0f, ch=71.0f;
          float cx=LX+16.0f, cw=LW_P-32.0f;
          int on=svc_on[i];
          unsigned int sc=on?0x0033ff66:0x00e0553c;

          rect(cx,cy,cw,ch,on?0x0007160d:0x00160807,0.94f);
          rect(cx,cy,cw,1.5f,on?0x001a7a38:0x00e0553c,0.55f);
          rect(cx,cy+ch-1.5f,cw,1.5f,on?0x001a7a38:0x00e0553c,0.55f);
          rect(cx,cy,5.0f,ch,sc,1.0f);

          /* LED 指示块 */
          rect(cx+16.0f,cy+27.0f,14.0f,16.0f,sc,on?(0.70f+0.30f*pulse):0.90f);
          rect(cx+19.0f,cy+30.0f,8.0f,10.0f,0x00e6fff0,on?0.45f:0.18f);

          snprintf(sb,sizeof sb,"%02d",i+1);
          text_s(cx+40.0f,cy+22.0f,sb,0x001a7a38,0.78f);

          text_s(cx+82.0f,cy+19.0f,svc_cn[i],on?0x0033ff66:0x00e0553c,0.88f);
          text_s(cx+264.0f,cy+22.0f,svcs[i],on?0x0045d9e0:0x00d9a441,0.76f);

          /* 右侧状态胶囊 */
          const char*stag=on?"● 运行中":"○ 已停止";
          float pw=142.0f;
          float px0=cx+cw-pw-12.0f;
          rect(px0,cy+15.0f,pw,40.0f,on?0x000b2617:0x00260d0b,0.95f);
          rect(px0,cy+15.0f,pw,1.5f,sc,0.75f);
          rect(px0,cy+53.5f,pw,1.5f,sc,0.75f);
          float stw=txt_w(stag,0.74f);
          text_s(px0+(pw-stw)*0.5f,cy+23.0f,stag,sc,0.74f);
        }
      }

      /* ---- 2. 系统信息与资源面板 (y=706..1464, h=758) ---- */
      {
        const float py=706.0f, ph=758.0f;
        P1_PANEL(LX,py,LW_P,ph);
        int up=(int)up_s;
        text_s(LX+18.0f,py+9.0f,"SYSTEM // KERNEL & RESOURCES",0x0045d9e0,0.82f);
        snprintf(sb,sizeof sb,"[UP %dd %02dh%02dm]",up/86400,(up%86400)/3600,(up%3600)/60);
        float rw=txt_w(sb,0.74f);
        text_s(RXE-18.0f-rw,py+10.0f,sb,0x0033ff66,0.74f);
        P1_DASH(LX+16.0f,RXE-16.0f,py+38.0f);

        /* 信息卡片区 */
        const char*lbls[5]={"内核 KERNEL","运行 UPTIME","渲染 RENDER","图形 GPU","亮度/音量"};
        char vals[5][96];
        snprintf(vals[0],sizeof vals[0],"linux_latte 7.2.0 (latte)");
        snprintf(vals[1],sizeof vals[1],"%d 天 %02d 小时 %02d 分",up/86400,(up%86400)/3600,(up%3600)/60);
        snprintf(vals[2],sizeof vals[2],"OpenGL ES 2.0 / Mesa Intel HD (CHV)");
        snprintf(vals[3],sizeof vals[3],"%.0f fps   旋转 %.0f°",g_fps,g_ang*57.2958f);
        snprintf(vals[4],sizeof vals[4],"背光 %d/255   音量 %d%%",bl,vol);

        for(int i=0;i<5;i++){
          float ry=py+52.0f+(float)i*50.0f;
          rect(LX+16.0f,ry,LW_P-32.0f,42.0f,(i%2)?0x0007120c:0x00050b08,0.92f);
          rect(LX+16.0f,ry,3.0f,42.0f,0x0045d9e0,0.85f);
          text_s(LX+32.0f,ry+9.0f,lbls[i],0x001a7a38,0.74f);
          text_s(LX+224.0f,ry+8.0f,vals[i],(i==2)?0x0045d9e0:0x0033ff66,0.78f);
        }

        P1_DOTS(LX+16.0f,RXE-16.0f,py+314.0f);
        text_s(LX+18.0f,py+326.0f,"ALLOCATION // SEGMENTED METERS",0x001a7a38,0.72f);

        /* 资源分段灯管 */
        float mf=(mem_t>0.0)?(float)(mem_u/mem_t):0.0f;
        float sf=(swp_t>0.0)?(float)(swp_u/swp_t):0.0f;
        float df=(dk_t>0.0)?(float)(dk_u/dk_t):0.0f;
        float bf=(bl>=0)?((float)bl/255.0f):0.0f;
        float vf=(vol>=0)?((float)vol/100.0f):0.0f;

        const char*mlbl[5]={"内存 MEM","交换 SWAP","磁盘 DISK","背光 BL","音量 VOL"};
        char mval[5][48];
        snprintf(mval[0],sizeof mval[0],"%.0f / %.0f MB",mem_u,mem_t);
        snprintf(mval[1],sizeof mval[1],"%.0f / %.0f MB",swp_u,swp_t);
        snprintf(mval[2],sizeof mval[2],"%.1f / %.1f GB",dk_u,dk_t);
        snprintf(mval[3],sizeof mval[3],"%d / 255",bl);
        snprintf(mval[4],sizeof mval[4],"%d%%",vol);
        float mfr[5]={mf,sf,df,bf,vf};
        unsigned int mcol[5]={0x0033ff66,0x00d9a441,0x0045d9e0,0x00d9a441,0x0033ff66};

        for(int i=0;i<5;i++){
          float ry=py+366.0f+(float)i*74.0f;
          rect(LX+16.0f,ry,LW_P-32.0f,62.0f,0x0007120c,0.92f);
          rect(LX+16.0f,ry,LW_P-32.0f,1.5f,0x001a7a38,0.55f);
          text_s(LX+28.0f,ry+17.0f,mlbl[i],0x001a7a38,0.76f);
          text_s(LX+176.0f,ry+17.0f,mval[i],mcol[i],0.78f);
          P1_BAR(LX+394.0f,ry+20.0f,400.0f,20.0f,24,mfr[i]);
        }
      }
    }

    /* ==================== 右栏 (x=858..1728, w=870) ==================== */
    {
      const float RX=858.0f, RW_P=870.0f, RXE=RX+RW_P;

      /* ---- 3A. 水平仪仪表盘 (x=858..1286, w=428, y=122..742, h=620) ---- */
      {
        const float px=RX, pw=428.0f, py=122.0f, ph=620.0f;
        P1_PANEL(px,py,pw,ph);
        float nx=(float)incli_x/90000.0f;
        float ny=(float)incli_y/90000.0f;
        if(nx>1.0f)nx=1.0f; if(nx<-1.0f)nx=-1.0f;
        if(ny>1.0f)ny=1.0f; if(ny<-1.0f)ny=-1.0f;
        int flat=(sqrtf(nx*nx+ny*ny)<0.08f);
        unsigned int bc=flat?0x0033ff66:0x0045d9e0;

        text_s(px+16.0f,py+9.0f,"LEVEL // 2-AXIS GYRO",0x0045d9e0,0.78f);
        const char*ltag=flat?"[LEVEL OK]":"[TILTED]";
        float rw=txt_w(ltag,0.70f);
        text_s(px+pw-16.0f-rw,py+11.0f,ltag,bc,0.70f);
        P1_DASH(px+14.0f,px+pw-14.0f,py+38.0f);

        /* 刻度仪表盘 */
        float lx=px+pw*0.5f, ly=py+246.0f, lr=154.0f;
        rect(lx-lr-10.0f,ly-1.0f,(lr+10.0f)*2.0f,2.0f,0x000e2618,0.85f);
        rect(lx-1.0f,ly-lr-10.0f,2.0f,(lr+10.0f)*2.0f,0x000e2618,0.85f);
        ring(lx,ly,lr,3.5f,0x001a7a38,0.95f);
        ring(lx,ly,lr*0.62f,2.0f,0x001a7a38,0.55f);
        ring(lx,ly,lr*0.24f,2.0f,flat?0x0033ff66:0x001a7a38,0.80f);

        /* 24 个外周刻度线 */
        for(int i=0;i<24;i++){
          float a=(float)i*6.2831853f/24.0f;
          int maj=(i%6==0);
          float r0=maj?(lr-16.0f):(lr-9.0f);
          float r1=lr-2.0f;
          for(float rr=r0;rr<=r1;rr+=3.0f){
            rect(lx+cosf(a)*rr-1.5f,ly+sinf(a)*rr-1.5f,3.0f,3.0f,maj?0x0045d9e0:0x001a7a38,maj?0.95f:0.65f);
          }
        }
        /* X/Y 轴刻度点 */
        for(int t=-3;t<=3;t++){
          if(t==0) continue;
          float off=(float)t*36.0f;
          rect(lx+off-1.5f,ly-7.0f,3.0f,14.0f,0x001a7a38,0.75f);
          rect(lx-7.0f,ly+off-1.5f,14.0f,3.0f,0x001a7a38,0.75f);
        }

        /* 气泡光标 */
        float bxx=lx+nx*lr*0.72f, byy=ly+ny*lr*0.72f;
        ring(bxx,byy,28.0f,4.0f,bc,0.90f);
        ring(bxx,byy,16.0f,14.0f,bc,0.55f);
        rect(bxx-4.0f,byy-4.0f,8.0f,8.0f,0x00e6fff0,0.95f);

        /* 底部遥测数值卡 */
        P1_DOTS(px+16.0f,px+pw-16.0f,py+426.0f);
        rect(px+16.0f,py+442.0f,pw-32.0f,52.0f,0x0007120c,0.92f);
        rect(px+16.0f,py+442.0f,4.0f,52.0f,bc,1.0f);
        text_s(px+30.0f,py+455.0f,"水平仪",0x001a7a38,0.76f);
        text_s(px+136.0f,py+452.0f,flat?"● 已水平":"◈ 倾斜中",bc,0.92f);

        snprintf(sb,sizeof sb,"X %+6ld",incli_x);
        text_s(px+18.0f,py+510.0f,sb,0x0033ff66,0.72f);
        P1_BAR(px+168.0f,py+514.0f,240.0f,14.0f,14,(nx+1.0f)*0.5f);

        snprintf(sb,sizeof sb,"Y %+6ld",incli_y);
        text_s(px+18.0f,py+554.0f,sb,0x0045d9e0,0.72f);
        P1_BAR(px+168.0f,py+558.0f,240.0f,14.0f,14,(ny+1.0f)*0.5f);
      }

      /* ---- 3B. 罗盘圆盘 (x=1300..1728, w=428, y=122..742, h=620) ---- */
      {
        const float px=RX+442.0f, pw=428.0f, py=122.0f, ph=620.0f;
        P1_PANEL(px,py,pw,ph);
        const char*dir = magn_heading<22.5f||magn_heading>=337.5f?"北":
                         magn_heading<67.5f?"东北":magn_heading<112.5f?"东":
                         magn_heading<157.5f?"东南":magn_heading<202.5f?"南":
                         magn_heading<247.5f?"西南":magn_heading<292.5f?"西":"西北";

        text_s(px+16.0f,py+9.0f,"COMPASS // MAGNETOMETER",0x0045d9e0,0.78f);
        snprintf(sb,sizeof sb,"[%03.0f° %s]",magn_heading,dir);
        float rw=txt_w(sb,0.70f);
        text_s(px+pw-16.0f-rw,py+11.0f,sb,0x0033ff66,0.70f);
        P1_DASH(px+14.0f,px+pw-14.0f,py+38.0f);

        float cx2=px+pw*0.5f, cy2=py+246.0f, cr=146.0f;
        ring(cx2,cy2,cr+8.0f,2.0f,0x0045d9e0,0.45f);
        ring(cx2,cy2,cr,3.5f,0x001a7a38,0.95f);
        ring(cx2,cy2,cr*0.76f,2.0f,0x001a7a38,0.50f);

        /* 36 刻度环 */
        for(int i=0;i<36;i++){
          float a=(float)i*6.2831853f/36.0f;
          int card=(i%9==0), maj=(i%3==0);
          float r0=card?(cr-20.0f):(maj?(cr-13.0f):(cr-7.0f));
          unsigned int tc=card?0x00d9a441:(maj?0x0045d9e0:0x001a7a38);
          for(float rr=r0;rr<=cr-2.0f;rr+=3.0f){
            rect(cx2+cosf(a)*rr-1.5f,cy2+sinf(a)*rr-1.5f,3.0f,3.0f,tc,card?0.95f:0.75f);
          }
        }

        /* N / E / S / W 方位标识 */
        text_s(cx2-8.0f,cy2-cr-28.0f,"N",0x00e0553c,0.88f);
        text_s(cx2+cr+14.0f,cy2-14.0f,"E",0x0045d9e0,0.84f);
        text_s(cx2-8.0f,cy2+cr+4.0f,"S",0x0033ff66,0.84f);
        text_s(cx2-cr-28.0f,cy2-14.0f,"W",0x0045d9e0,0.84f);

        /* 指针（用 rect 步进绘制北红南绿双针）*/
        {
          float rad=((float)magn_heading-90.0f)*3.14159265f/180.0f;
          float ca=cosf(rad), sa=sinf(rad);
          for(float t=8.0f;t<cr*0.78f;t+=3.0f){
            rect(cx2+ca*t-2.5f,cy2+sa*t-2.5f,5.0f,5.0f,0x00e0553c,0.95f);
            rect(cx2-ca*t*0.85f-2.0f,cy2-sa*t*0.85f-2.0f,4.0f,4.0f,0x001a7a38,0.90f);
          }
          rect(cx2+ca*(cr*0.78f)-4.0f,cy2+sa*(cr*0.78f)-4.0f,8.0f,8.0f,0x00e6fff0,0.95f);
          ring(cx2,cy2,10.0f,3.5f,0x0045d9e0,0.95f);
          rect(cx2-3.0f,cy2-3.0f,6.0f,6.0f,0x00e6fff0,1.0f);
        }

        /* 底部方位读数 */
        P1_DOTS(px+16.0f,px+pw-16.0f,py+426.0f);
        rect(px+16.0f,py+442.0f,pw-32.0f,78.0f,0x0007120c,0.92f);
        rect(px+16.0f,py+442.0f,4.0f,78.0f,0x0033ff66,1.0f);
        text_s(px+30.0f,py+450.0f,"HEADING",0x001a7a38,0.68f);
        snprintf(sb,sizeof sb,"%.0f°",magn_heading);
        text_s(px+30.0f,py+472.0f,sb,0x0033ff66,1.20f);
        float dw=txt_w(dir,1.15f);
        text_s(px+pw-30.0f-dw,py+466.0f,dir,0x0045d9e0,1.15f);

        text_s(px+18.0f,py+546.0f,"AZIMUTH",0x001a7a38,0.70f);
        P1_BAR(px+142.0f,py+550.0f,266.0f,16.0f,18,(float)(magn_heading/360.0));
      }

      /* ---- 4. WiFi 信号曲线面板 (x=858..1728, w=870, y=754..1464, h=710) ---- */
      {
        const float py=754.0f, ph=710.0f;
        P1_PANEL(RX,py,RW_P,ph);
        text_s(RX+18.0f,py+9.0f,"WLAN RF // SIGNAL SPECTRUM",0x0045d9e0,0.82f);
        snprintf(sb,sizeof sb,"[%d dBm // LINK %d%%]",wifi_level,wifi_link);
        float rw=txt_w(sb,0.74f);
        text_s(RXE-18.0f-rw,py+10.0f,sb,(wifi_level>=-65)?0x0033ff66:0x00d9a441,0.74f);
        P1_DASH(RX+16.0f,RXE-16.0f,py+38.0f);

        /* 顶部信号强度卡 */
        rect(RX+16.0f,py+52.0f,RW_P-32.0f,86.0f,0x0007120c,0.92f);
        rect(RX+16.0f,py+52.0f,RW_P-32.0f,1.5f,0x001a7a38,0.6f);
        rect(RX+16.0f,py+136.5f,RW_P-32.0f,1.5f,0x001a7a38,0.6f);
        text_s(RX+30.0f,py+60.0f,"RSSI LEVEL",0x001a7a38,0.68f);
        snprintf(sb,sizeof sb,"%d dBm",wifi_level);
        text_s(RX+30.0f,py+84.0f,sb,(wifi_level>=-65)?0x0033ff66:0x00d9a441,1.18f);

        text_s(RX+280.0f,py+60.0f,"LINK QUALITY",0x001a7a38,0.68f);
        snprintf(sb,sizeof sb,"%d%%",wifi_link);
        text_s(RX+280.0f,py+86.0f,sb,0x0045d9e0,1.02f);
        P1_BAR(RX+396.0f,py+92.0f,436.0f,18.0f,24,(float)wifi_link/100.0f);

        snprintf(sb,sizeof sb,"TRACE // %03d / 100 SAMPLES",wifi_n);
        text_s(RX+18.0f,py+152.0f,sb,0x001a7a38,0.70f);
        text_s(RXE-220.0f,py+152.0f,"-90 .. -30 dBm",0x0045d9e0,0.70f);

        /* 分段柱状图网格 */
        float gx=RX+18.0f, gy=py+184.0f, gw=RW_P-36.0f, gh=480.0f;
        rect(gx,gy,gw,gh,0x00030705,0.95f);
        rect(gx,gy,gw,1.5f,0x001a7a38,0.65f);
        rect(gx,gy+gh-1.5f,gw,1.5f,0x001a7a38,0.65f);
        P1_DOTS(gx+4.0f,gx+gw-4.0f,gy+gh*0.25f);
        P1_DOTS(gx+4.0f,gx+gw-4.0f,gy+gh*0.50f);
        P1_DOTS(gx+4.0f,gx+gw-4.0f,gy+gh*0.75f);

        int cols=40, nbrick=26;
        float cstep=gw/(float)cols;
        float bstep=(gh-16.0f)/(float)nbrick;
        for(int i=0;i<cols && i<wifi_n;i++){
          int idx=(wifi_n<cols)?i:(wifi_n-cols+i);
          double norm=(wifi_hist[idx]+90.0)/60.0;
          if(norm<0.0)norm=0.0; if(norm>1.0)norm=1.0;
          int lit=(int)(norm*(double)nbrick+0.5);
          if(norm>0.01 && lit<1) lit=1;
          if(lit>nbrick) lit=nbrick;
          float cx=gx+(float)i*cstep+2.0f, cw=cstep-4.0f;
          for(int s=0;s<nbrick;s++){
            float sy=gy+gh-10.0f-(float)(s+1)*bstep+2.0f;
            float bh=bstep-4.0f; if(bh<2.0f) bh=2.0f;
            if(s<lit){
              float sf=(float)(s+1)/(float)nbrick;
              unsigned int cc=lerp_col(0x00d9a441,0x0033ff66,sf);
              if(sf>0.75f) cc=lerp_col(0x0033ff66,0x0045d9e0,(sf-0.75f)/0.25f);
              rect(cx,sy,cw,bh,cc,(s==lit-1)?1.0f:0.86f);
            } else {
              rect(cx,sy,cw,bh,0x00091610,0.45f);
            }
          }
          if(lit>0){
            float ty=gy+gh-10.0f-(float)lit*bstep+2.0f;
            rect(cx,ty,cw,3.0f,0x00e6fff0,0.75f);
          }
        }
        text_s(gx+8.0f,gy+gh+8.0f,"PAST",0x001a7a38,0.68f);
        float nw=txt_w("NOW",0.68f);
        text_s(gx+gw-nw-8.0f,gy+gh+8.0f,"NOW",0x0033ff66,0.68f);
      }
    }

    #undef P1_PANEL
    #undef P1_DASH
    #undef P1_DOTS
    #undef P1_BAR
  }
  else if(page==2){
    /* ===== 控制页：CRT 硬件控制台（严格保持交互热区坐标）===== */
    #define P2_PANEL(px,py,pw,ph) do { \
      float _x=(px), _y=(py), _w=(pw), _h=(ph); \
      rect(_x,_y,_w,_h,0x00050b08,0.92f); \
      rect(_x,_y,_w,2.0f,0x001a7a38,0.85f); \
      rect(_x,_y+_h-2.0f,_w,2.0f,0x001a7a38,0.85f); \
      rect(_x,_y,2.0f,_h,0x001a7a38,0.85f); \
      rect(_x+_w-2.0f,_y,2.0f,_h,0x0045d9e0,0.65f); \
      rect(_x+4.0f,_y+4.0f,_w-8.0f,1.0f,0x001a7a38,0.35f); \
      rect(_x+4.0f,_y+_h-5.0f,_w-8.0f,1.0f,0x001a7a38,0.35f); \
      rect(_x+4.0f,_y+4.0f,1.0f,_h-8.0f,0x001a7a38,0.35f); \
      rect(_x+_w-5.0f,_y+4.0f,1.0f,_h-8.0f,0x0045d9e0,0.28f); \
      rect(_x,_y,20.0f,3.5f,0x0033ff66,0.95f); rect(_x,_y,3.5f,20.0f,0x0033ff66,0.95f); \
      rect(_x+_w-20.0f,_y,20.0f,3.5f,0x0045d9e0,0.95f); rect(_x+_w-3.5f,_y,3.5f,20.0f,0x0045d9e0,0.95f); \
      rect(_x,_y+_h-3.5f,20.0f,3.5f,0x0045d9e0,0.95f); rect(_x,_y+_h-20.0f,3.5f,20.0f,0x0045d9e0,0.95f); \
      rect(_x+_w-20.0f,_y+_h-3.5f,20.0f,3.5f,0x0033ff66,0.95f); rect(_x+_w-3.5f,_y+_h-20.0f,3.5f,20.0f,0x0033ff66,0.95f); \
    } while(0)

    #define P2_DASH(dx0,dx1,dy) do { \
      for(float _dx=(dx0); _dx<(dx1)-4.0f; _dx+=11.0f) \
        rect(_dx,(dy),6.0f,2.0f,0x001a7a38,0.75f); \
    } while(0)

    #define P2_BAR(bx,by,bw,bh,nseg,frac_expr) do { \
      float _bx=(bx), _by=(by), _bw=(bw), _bh=(bh), _fr=(frac_expr); \
      int _ns=(nseg); \
      if(_fr<0.0f) _fr=0.0f; if(_fr>1.0f) _fr=1.0f; \
      rect(_bx-3.0f,_by-2.0f,_bw+6.0f,_bh+4.0f,0x001a7a38,0.75f); \
      rect(_bx-1.5f,_by-0.5f,_bw+3.0f,_bh+1.0f,0x00040906,1.0f); \
      float _st=_bw/(float)_ns; \
      for(int _s=0;_s<_ns;_s++){ \
        float _sf=(float)(_s+1)/(float)_ns; \
        float _sx=_bx+(float)_s*_st+1.2f, _sw=_st-2.4f; \
        if(_sw<1.5f) _sw=1.5f; \
        if(_fr>0.005f && ((float)_s/(float)_ns)<_fr){ \
          unsigned int _lc=heat(_sf*0.90f); \
          rect(_sx,_by,_sw,_bh,_lc,0.95f); \
          rect(_sx,_by+3.0f,_sw,(_bh>7.0f)?(_bh-6.0f):2.0f,0x00e6fff0,0.26f); \
        } else { \
          rect(_sx,_by+1.5f,_sw,_bh-3.0f,0x000b1d13,0.88f); \
        } \
      } \
    } while(0)

    /* 机械按键宏：外描边 + 内凹暗槽 + 顶部高光 + 四角铆钉 + 居中文字 */
    #define P2_BTN(bx,by,bw,bh,col,lbl,sc) do { \
      float _x=(bx), _y=(by), _w=(bw), _h=(bh), _sc=(sc); \
      unsigned int _c=(col); \
      rect(_x,_y,_w,_h,_c,0.92f); \
      rect(_x+3.0f,_y+3.0f,_w-6.0f,_h-6.0f,0x0006100b,1.0f); \
      rect(_x+6.0f,_y+6.0f,_w-12.0f,2.5f,_c,0.50f); \
      rect(_x+6.0f,_y+_h-8.5f,_w-12.0f,2.5f,0x00020503,0.95f); \
      rect(_x,_y,8.0f,8.0f,0x00e6fff0,0.65f); \
      rect(_x+_w-8.0f,_y+_h-8.0f,8.0f,8.0f,0x00e6fff0,0.65f); \
      float _tw=txt_w((lbl),_sc); \
      text_s(_x+(_w-_tw)*0.5f,_y+(_h-28.0f*_sc)*0.5f,(lbl),_c,_sc); \
    } while(0)

    char cb[160];
    float pulse=0.5f+0.5f*sinf((float)(nowms()%62831L)*0.005f);
    float bl_f=(bl>=0)?((float)bl/255.0f):0.0f;
    float vol_f=(vol>=0)?((float)vol/100.0f):0.0f;

    /* ---- CRT 底板与扫描线 ---- */
    rect(20.0f,64.0f,1712.0f,1404.0f,0x00040806,1.0f);
    for(float sy=72.0f;sy<1464.0f;sy+=14.0f){
      rect(24.0f,sy,1704.0f,2.0f,0x0008160f,0.38f);
    }

    /* ---- 顶遥测条 (y=68..112) ---- */
    {
      rect(24.0f,68.0f,1704.0f,44.0f,0x0007120c,0.95f);
      rect(24.0f,68.0f,1704.0f,2.0f,0x001a7a38,0.9f);
      rect(24.0f,110.0f,1704.0f,2.0f,0x0045d9e0,0.65f);
      rect(24.0f,68.0f,16.0f,4.0f,0x0045d9e0,1.0f); rect(24.0f,68.0f,4.0f,18.0f,0x0045d9e0,1.0f);
      rect(1712.0f,68.0f,16.0f,4.0f,0x0045d9e0,1.0f); rect(1724.0f,68.0f,4.0f,18.0f,0x0045d9e0,1.0f);

      float led_a=0.55f+0.45f*pulse;
      rect(40.0f,81.0f,16.0f,16.0f,0x0045d9e0,led_a);
      rect(43.0f,84.0f,10.0f,10.0f,0x00e6fff0,led_a*0.55f);
      text_s(68.0f,79.0f,"CTRL-02 // HARDWARE & ENV CONSOLE",0x0045d9e0,0.84f);

      snprintf(cb,sizeof cb,"BL %d/255 // VOL %d%% // %s",bl,vol,wx_city[0]?wx_city:"--");
      float rw=txt_w(cb,0.78f);
      text_s(1712.0f-rw,80.0f,cb,0x0033ff66,0.78f);
    }

    /* ==================== 左栏：交互控制面板 (x=24..944, w=920) ==================== */
    {
      const float LX=24.0f, LW_C=920.0f, RXE=LX+LW_C;

      /* ---- 1. 屏幕亮度面板 (y=122..332, h=210) ----
       * 热区要求：-20 行7-9 列4-12 (x=64..208, y=224..320)
       *           +20 行7-9 列19-27 (x=304..448, y=224..320)
       */
      {
        const float py=122.0f, ph=210.0f;
        P2_PANEL(LX,py,LW_C,ph);
        text_s(LX+18.0f,py+9.0f,"DISPLAY // BACKLIGHT PWM",0x0045d9e0,0.80f);
        snprintf(cb,sizeof cb,"[%d / 255]",bl);
        float rw=txt_w(cb,0.76f);
        text_s(RXE-18.0f-rw,py+10.0f,cb,0x00d9a441,0.76f);
        P2_DASH(LX+16.0f,RXE-16.0f,py+38.0f);

        text_s(LX+40.0f,py+50.0f,"屏幕亮度",0x0033ff66,0.88f);
        snprintf(cb,sizeof cb,"%3.0f%%",bl_f*100.0f);
        text_s(LX+196.0f,py+50.0f,cb,0x00d9a441,0.88f);

        /* 严格对齐热区的按钮 */
        P2_BTN(64.0f, 224.0f, 144.0f, 96.0f, 0x0045d9e0, "- 20", 1.05f);
        P2_BTN(304.0f,224.0f, 144.0f, 96.0f, 0x0033ff66, "+ 20", 1.05f);

        /* 右侧电平灯管 */
        rect(476.0f,224.0f,444.0f,96.0f,0x0007120c,0.92f);
        rect(476.0f,224.0f,444.0f,1.5f,0x001a7a38,0.6f);
        rect(476.0f,318.5f,444.0f,1.5f,0x001a7a38,0.6f);
        text_s(494.0f,236.0f,"LUM-OUTPUT",0x001a7a38,0.70f);
        snprintf(cb,sizeof cb,"%d / 255",bl);
        float bw=txt_w(cb,0.74f);
        text_s(904.0f-bw,236.0f,cb,0x00d9a441,0.74f);
        P2_BAR(496.0f,274.0f,404.0f,24.0f,22,bl_f);
      }

      /* ---- 2. 音量控制面板 (y=344..534, h=190) ----
       * 热区要求：-20% 行13-15 列4-12 (x=64..208, y=416..512)
       *           +20% 行13-15 列19-27 (x=304..448, y=416..512)
       */
      {
        const float py=344.0f, ph=190.0f;
        P2_PANEL(LX,py,LW_C,ph);
        text_s(LX+18.0f,py+9.0f,"AUDIO // MASTER GAIN",0x0045d9e0,0.80f);
        snprintf(cb,sizeof cb,"[%d%%]",vol);
        float rw=txt_w(cb,0.76f);
        text_s(RXE-18.0f-rw,py+10.0f,cb,(vol==0)?0x00e0553c:0x0033ff66,0.76f);
        P2_DASH(LX+16.0f,RXE-16.0f,py+38.0f);

        text_s(LX+40.0f,py+44.0f,"主音量",0x0033ff66,0.86f);
        text_s(LX+196.0f,py+46.0f,(vol==0)?"○ 静音":"● 输出",
               (vol==0)?0x00e0553c:0x0033ff66,0.78f);

        P2_BTN(64.0f, 416.0f, 144.0f, 96.0f, 0x0045d9e0, "- 20%", 1.00f);
        P2_BTN(304.0f,416.0f, 144.0f, 96.0f, 0x0033ff66, "+ 20%", 1.00f);

        rect(476.0f,416.0f,444.0f,96.0f,0x0007120c,0.92f);
        rect(476.0f,416.0f,444.0f,1.5f,0x001a7a38,0.6f);
        rect(476.0f,510.5f,444.0f,1.5f,0x001a7a38,0.6f);
        text_s(494.0f,428.0f,"GAIN LEVEL",0x001a7a38,0.70f);
        snprintf(cb,sizeof cb,"%d%%",vol);
        float vw=txt_w(cb,0.76f);
        text_s(904.0f-vw,428.0f,cb,0x0033ff66,0.76f);
        P2_BAR(496.0f,466.0f,404.0f,24.0f,22,vol_f);
      }

      /* ---- 3. 自动亮度面板 (y=546..792, h=246) ----
       * 热区要求：切换 行21-23 列4-13 (x=64..224, y=672..768)
       */
      {
        const float py=546.0f, ph=246.0f;
        P2_PANEL(LX,py,LW_C,ph);
        unsigned int ac=auto_bright?0x0033ff66:0x00d9a441;
        text_s(LX+18.0f,py+9.0f,"OPTICAL // AUTO-BRIGHTNESS",0x0045d9e0,0.80f);
        const char*atag=auto_bright?"[AUTO-ALS]":"[FIXED]";
        float rw=txt_w(atag,0.74f);
        text_s(RXE-18.0f-rw,py+10.0f,atag,ac,0.74f);
        P2_DASH(LX+16.0f,RXE-16.0f,py+38.0f);

        /* 状态指示条 */
        rect(LX+40.0f,py+56.0f,14.0f,16.0f,ac,auto_bright?(0.7f+0.3f*pulse):0.85f);
        text_s(LX+68.0f,py+51.0f,"自动亮度",0x0033ff66,0.86f);
        text_s(LX+216.0f,py+52.0f,auto_bright?"● 开（按环境光）":"○ 关（固定值）",ac,0.80f);

        P2_BTN(64.0f, 672.0f, 160.0f, 96.0f, ac, "切换", 1.05f);

        rect(248.0f,672.0f,672.0f,96.0f,0x0007120c,0.92f);
        rect(248.0f,672.0f,672.0f,1.5f,0x001a7a38,0.6f);
        rect(248.0f,766.5f,672.0f,1.5f,0x001a7a38,0.6f);
        snprintf(cb,sizeof cb,"环境光 ALS: %d   背光: %d/255",als_raw,bl);
        text_s(268.0f,684.0f,cb,0x0045d9e0,0.76f);
        float als_f=(float)als_raw/1200.0f;
        P2_BAR(268.0f,724.0f,632.0f,22.0f,30,als_f);
      }

      /* Charging limits persist beyond a process lifetime: read-only in this release. */
      {
        const float py=804.0f, ph=280.0f;
        P2_PANEL(LX,py,LW_C,ph);
        text_s(LX+18.0f,py+9.0f,"POWER // READ ONLY",0x0045d9e0,0.80f);
        P2_DASH(LX+16.0f,RXE-16.0f,py+38.0f);
        text_s(LX+40.0f,py+70.0f,"充电写控制未提供",0x00d9a441,0.92f);
        text_s(LX+40.0f,py+124.0f,"不会改变充电电流或电量上限",0x001a7a38,0.78f);
        text_s(LX+40.0f,py+186.0f,"CHARGER SETTINGS REMAIN UNDER SYSTEM CONTROL",0x001a7a38,0.68f);
      }

      /* ---- 5. 城市选择面板 (y=1096..1464, h=368) ----
       * 热区要求：◀ 上一 行41-43 列4-13 (x=64..224, y=1312..1408)
       *           下一 ▶ 行41-43 列19-28 (x=304..464, y=1312..1408)
       */
      {
        const float py=1096.0f, ph=368.0f;
        P2_PANEL(LX,py,LW_C,ph);
        text_s(LX+18.0f,py+9.0f,"GEO // WEATHER CITY SELECT",0x0045d9e0,0.80f);
        snprintf(cb,sizeof cb,"[SLOT %02d / %02d]",city_idx+1,NCITY);
        float rw=txt_w(cb,0.74f);
        text_s(RXE-18.0f-rw,py+10.0f,cb,0x0033ff66,0.74f);
        P2_DASH(LX+16.0f,RXE-16.0f,py+38.0f);

        rect(LX+40.0f,py+56.0f,LW_C-80.0f,112.0f,0x0007120c,0.92f);
        rect(LX+40.0f,py+56.0f,5.0f,112.0f,0x0033ff66,1.0f);
        text_s(LX+62.0f,py+66.0f,"CURRENT STATION",0x001a7a38,0.68f);
        snprintf(cb,sizeof cb,"%s",wx_city[0]?wx_city:"未设置");
        text_s(LX+62.0f,py+96.0f,cb,0x0033ff66,1.42f);
        snprintf(cb,sizeof cb,"PROVINCE // %s",wx_region[0]?wx_region:"--");
        float regw=txt_w(cb,0.84f);
        text_s(RXE-62.0f-regw,py+110.0f,cb,0x0045d9e0,0.84f);

        /* 严格对齐热区的切换按钮 */
        P2_BTN(64.0f, 1312.0f, 160.0f, 96.0f, 0x0045d9e0, "◀ 上一", 0.92f);
        P2_BTN(304.0f,1312.0f, 160.0f, 96.0f, 0x0033ff66, "下一 ▶", 0.92f);

        /* 城市索引 LED 槽位指示 */
        rect(488.0f,1312.0f,432.0f,96.0f,0x0007120c,0.92f);
        rect(488.0f,1312.0f,432.0f,1.5f,0x001a7a38,0.6f);
        rect(488.0f,1406.5f,432.0f,1.5f,0x001a7a38,0.6f);
        snprintf(cb,sizeof cb,"共 %d 个预设城市，点击切换",NCITY);
        text_s(506.0f,1324.0f,cb,0x001a7a38,0.72f);
        for(int i=0;i<NCITY && i<16;i++){
          float sx=506.0f+(float)i*38.0f;
          int act=(i==city_idx);
          rect(sx,1362.0f,30.0f,26.0f,act?0x0033ff66:0x000b1d13,act?0.95f:0.88f);
          if(act) rect(sx+4.0f,1366.0f,22.0f,6.0f,0x00e6fff0,0.45f);
        }
      }
    }

    /* ==================== 右栏：硬件遥测矩阵 (x=960..1728, w=768) ==================== */
    {
      const float RX=960.0f, RW_C=768.0f, RXE=RX+RW_C;

      /* ---- 1. 双环形输出表盘 (y=122..534, h=412) ---- */
      {
        const float py=122.0f, ph=412.0f;
        P2_PANEL(RX,py,RW_C,ph);
        text_s(RX+18.0f,py+9.0f,"TELEMETRY // OUTPUT DIALS",0x0045d9e0,0.80f);
        float rw=txt_w("[LIVE]",0.72f);
        text_s(RXE-18.0f-rw,py+10.0f,"[LIVE]",0x0033ff66,0.72f);
        P2_DASH(RX+16.0f,RXE-16.0f,py+38.0f);

        /* 左表盘：背光 */
        float c1x=RX+192.0f, c1y=py+184.0f, r1=106.0f;
        ring(c1x,c1y,r1+6.0f,2.0f,0x001a7a38,0.65f);
        ring(c1x,c1y,r1,5.0f,heat(bl_f*0.85f),0.90f);
        ring(c1x,c1y,r1-16.0f,2.0f,0x001a7a38,0.45f);
        for(int s=0;s<20;s++){
          float a=-2.356f+(float)s*(4.712f/19.0f)-1.5708f;
          int lit=((float)s/19.0f)<=bl_f;
          rect(c1x+cosf(a)*(r1-9.0f)-3.0f,c1y+sinf(a)*(r1-9.0f)-3.0f,
               6.0f,6.0f,lit?0x00d9a441:0x000b1d13,lit?0.95f:0.75f);
        }
        snprintf(cb,sizeof cb,"%3.0f%%",bl_f*100.0f);
        float bw1=txt_w(cb,1.25f);
        text_s(c1x-bw1*0.5f,c1y-22.0f,cb,0x00d9a441,1.25f);
        float blw=txt_w("BACKLIGHT",0.68f);
        text_s(c1x-blw*0.5f,c1y+24.0f,"BACKLIGHT",0x001a7a38,0.68f);

        /* 右表盘：音量 */
        float c2x=RX+576.0f, c2y=py+184.0f;
        ring(c2x,c2y,r1+6.0f,2.0f,0x001a7a38,0.65f);
        ring(c2x,c2y,r1,5.0f,(vol==0)?0x00e0553c:0x0033ff66,0.90f);
        ring(c2x,c2y,r1-16.0f,2.0f,0x001a7a38,0.45f);
        for(int s=0;s<20;s++){
          float a=-2.356f+(float)s*(4.712f/19.0f)-1.5708f;
          int lit=((float)s/19.0f)<=vol_f;
          rect(c2x+cosf(a)*(r1-9.0f)-3.0f,c2y+sinf(a)*(r1-9.0f)-3.0f,
               6.0f,6.0f,lit?0x0033ff66:0x000b1d13,lit?0.95f:0.75f);
        }
        snprintf(cb,sizeof cb,"%3d%%",vol);
        float vw1=txt_w(cb,1.25f);
        text_s(c2x-vw1*0.5f,c2y-22.0f,cb,(vol==0)?0x00e0553c:0x0033ff66,1.25f);
        float vlw=txt_w("AUDIO VOL",0.68f);
        text_s(c2x-vlw*0.5f,c2y+24.0f,"AUDIO VOL",0x001a7a38,0.68f);

        /* 底部 ALS 光照条 */
        rect(RX+18.0f,py+326.0f,RW_C-36.0f,68.0f,0x0007120c,0.92f);
        rect(RX+18.0f,py+326.0f,4.0f,68.0f,0x0045d9e0,1.0f);
        text_s(RX+34.0f,py+344.0f,"ALS SENSOR",0x001a7a38,0.74f);
        snprintf(cb,sizeof cb,"%5d",als_raw);
        text_s(RX+198.0f,py+342.0f,cb,0x0045d9e0,0.84f);
        P2_BAR(RX+312.0f,py+348.0f,420.0f,20.0f,24,(float)als_raw/1200.0f);
      }

      /* ---- 2. 控制策略联锁矩阵 (y=546..1084, h=538) ---- */
      {
        const float py=546.0f, ph=538.0f;
        P2_PANEL(RX,py,RW_C,ph);
        text_s(RX+18.0f,py+9.0f,"INTERLOCK // HARDWARE POLICY",0x0045d9e0,0.80f);
        float rw=txt_w("[4 CHANNELS]",0.72f);
        text_s(RXE-18.0f-rw,py+10.0f,"[4 CHANNELS]",0x001a7a38,0.72f);
        P2_DASH(RX+16.0f,RXE-16.0f,py+38.0f);

        const char*ch_name[4]={"CH-01 // BACKLIGHT PWM","CH-02 // ALSA MIXER",
                               "CH-03 // ALS FEEDBACK","CH-04 // CHARGE GUARD"};
        char ch_desc[4][64];
        snprintf(ch_desc[0],sizeof ch_desc[0],"LCD 背光输出 %d / 255 (%s)",bl,auto_bright?"自动跟踪":"手动锁定");
        snprintf(ch_desc[1],sizeof ch_desc[1],"音频主通道增益 %d%%",vol);
        snprintf(ch_desc[2],sizeof ch_desc[2],"光敏原始计数 %d",als_raw);
        snprintf(ch_desc[3],sizeof ch_desc[3],"充电只读，首版不修改电流或上限");

        const char*ch_tag[4]={
          auto_bright?"[AUTO]":"[MANUAL]",
          (vol>0)?"[ACTIVE]":"[MUTED]",
          auto_bright?"[ENGAGED]":"[IDLE]",
          "[READ ONLY]"
        };
        unsigned int ch_col[4]={
          0x00d9a441,
          (vol>0)?0x0033ff66:0x00e0553c,
          auto_bright?0x0033ff66:0x001a7a38,
          0x001a7a38
        };

        for(int k=0;k<4;k++){
          float cy=py+56.0f+(float)k*118.0f, ch=104.0f;
          rect(RX+18.0f,cy,RW_C-36.0f,ch,0x0007120c,0.94f);
          rect(RX+18.0f,cy,RW_C-36.0f,1.5f,0x001a7a38,0.55f);
          rect(RX+18.0f,cy+ch-1.5f,RW_C-36.0f,1.5f,0x001a7a38,0.55f);
          rect(RX+18.0f,cy,5.0f,ch,ch_col[k],1.0f);

          rect(RX+36.0f,cy+22.0f,14.0f,16.0f,ch_col[k],0.92f);
          rect(RX+39.0f,cy+25.0f,8.0f,10.0f,0x00e6fff0,0.42f);

          text_s(RX+62.0f,cy+15.0f,ch_name[k],0x0045d9e0,0.78f);
          text_s(RX+62.0f,cy+56.0f,ch_desc[k],0x0033ff66,0.80f);

          float tw=txt_w(ch_tag[k],0.74f);
          text_s(RXE-34.0f-tw,cy+17.0f,ch_tag[k],ch_col[k],0.74f);
        }
      }

      /* ---- 3. 城市编号矩阵 (y=1096..1464, h=368) ---- */
      {
        const float py=1096.0f, ph=368.0f;
        P2_PANEL(RX,py,RW_C,ph);
        text_s(RX+18.0f,py+9.0f,"MATRIX // STATION INDEX",0x0045d9e0,0.80f);
        snprintf(cb,sizeof cb,"[%02d TARGETS]",NCITY);
        float rw=txt_w(cb,0.72f);
        text_s(RXE-18.0f-rw,py+10.0f,cb,0x0033ff66,0.72f);
        P2_DASH(RX+16.0f,RXE-16.0f,py+38.0f);

        for(int i=0;i<NCITY && i<10;i++){
          int ci=i%5, ri=i/5;
          float sx=RX+18.0f+(float)ci*148.0f, sy=py+58.0f+(float)ri*144.0f;
          float sw=138.0f, sh=128.0f;
          int act=(i==city_idx);
          rect(sx,sy,sw,sh,act?0x000b2617:0x0007120c,0.95f);
          rect(sx,sy,sw,2.0f,act?0x0033ff66:0x001a7a38,act?0.95f:0.55f);
          rect(sx,sy+sh-2.0f,sw,2.0f,act?0x0045d9e0:0x001a7a38,act?0.85f:0.45f);
          rect(sx,sy,4.0f,sh,act?0x0033ff66:0x001a7a38,act?1.0f:0.65f);

          snprintf(cb,sizeof cb,"ST-%02d",i+1);
          text_s(sx+14.0f,sy+14.0f,cb,act?0x0045d9e0:0x001a7a38,0.72f);
          rect(sx+sw-22.0f,sy+16.0f,10.0f,10.0f,act?0x0033ff66:0x000b1d13,act?0.95f:0.8f);

          if(act){
            text_s(sx+14.0f,sy+54.0f,wx_city[0]?wx_city:"--",0x0033ff66,0.92f);
            text_s(sx+14.0f,sy+92.0f,wx_region[0]?wx_region:"--",0x00d9a441,0.68f);
          } else {
            text_s(sx+14.0f,sy+56.0f,"STANDBY",0x001a7a38,0.66f);
            text_s(sx+14.0f,sy+90.0f,"READY",0x00165833,0.64f);
          }
        }
      }
    }

    #undef P2_PANEL
    #undef P2_DASH
    #undef P2_BAR
    #undef P2_BTN
  }

  else if(page>=3 && page<=5){
    rect(32.0f,120.0f,1680.0f,300.0f,0x00050b08,1.0f);
    text_s(64.0f,160.0f,"LOCAL-ONLY PUBLIC RELEASE",0x0033ff66,1.1f);
    text_s(64.0f,230.0f,"WiFi management, SSH, online media and account login are unavailable.",0x0045d9e0,0.85f);
    text_s(64.0f,290.0f,"Use the overview, services, controls and read-only diagnostics tabs.",0x0045d9e0,0.85f);
  }
  else if(page==6){
    draw_terminal_page(&tm);
  }

  /* ---------- 底栏：机械拨动开关组 (y=(LH-66)..LH) ---------- */
  {
    const float by=(float)(LH-66);
    float bt_pulse=0.5f+0.5f*sinf((float)(nowms()%62831L)*0.005f);
    for(float sy=by+8.0f;sy<(float)LH-2.0f;sy+=14.0f){
      rect(0.0f,sy,(float)LW,2.0f,0x0008160f,0.36f);
    }
    rect(0.0f,by,(float)LW,2.5f,0x0045d9e0,0.72f);
    rect(0.0f,by+3.0f,(float)LW,1.0f,0x001a7a38,0.55f);

    /* 左侧拨动开关槽 (col 0..57, x=24..930) */
    rect(24.0f,by+6.0f,906.0f,57.0f,0x00030705,0.96f);
    rect(24.0f,by+6.0f,906.0f,1.5f,0x001a7a38,0.75f);
    rect(24.0f,by+61.5f,906.0f,1.5f,0x001a7a38,0.65f);
    rect(24.0f,by+6.0f,14.0f,3.0f,0x0033ff66,0.90f); rect(24.0f,by+6.0f,3.0f,14.0f,0x0033ff66,0.90f);
    rect(916.0f,by+6.0f,14.0f,3.0f,0x0045d9e0,0.90f); rect(927.0f,by+6.0f,3.0f,14.0f,0x0045d9e0,0.90f);

    static const char*const tab_lbl[7]={"概览","服务","控制","网络","音乐","视频","TERMINAL"};
    static const char*const tab_desc[7]={
      "BUS // CH-01 OVERVIEW",
      "BUS // CH-02 DAEMONS",
      "BUS // CH-03 CONTROLS",
      "BUS // CH-04 WIRELESS",
      "BUS // CH-05 CRT-AUDIO",
      "BUS // CH-06 RESERVED",
      "BUS // CH-07 TERMINAL"
    };
    for(int k=0;k<7;k++){
      /* 严格保持在 col 2..9 / 10..17 / 18..25 / 26..33 / 34..41 / 42..49 / 50..57 (每格 8 列 = 128px 步距) */
      float sx=32.0f+(float)k*128.0f, sy=by+8.0f, sw=122.0f, sh=53.0f;
      int act=(page==k);
      float asc=(k==6)?0.66f:0.86f;
      float isc=(k==6)?0.64f:0.84f;
      float ay=(k==6)?14.0f:11.0f;
      float iy=(k==6)?15.0f:12.0f;
      if(act){
        rect(sx,sy,sw,sh,0x0045d9e0,0.95f);
        rect(sx+2.0f,sy+2.0f,sw-4.0f,sh-4.0f,0x000d2e24,1.0f);
        rect(sx+4.0f,sy+4.0f,sw-8.0f,2.5f,0x0033ff66,0.65f);
        /* 拨动开关指示滑块（拨向上位并点亮）*/
        rect(sx+8.0f,sy+10.0f,10.0f,24.0f,0x00040906,1.0f);
        rect(sx+9.0f,sy+11.0f,8.0f,12.0f,0x0033ff66,0.95f);
        rect(sx+11.0f,sy+13.0f,4.0f,8.0f,0x00e6fff0,0.85f);
        /* 高亮标签 + 发光下划条 */
        float lw_t=txt_w(tab_lbl[k],asc);
        text_s(sx+22.0f+(92.0f-lw_t)*0.5f,sy+ay,tab_lbl[k],0x00e6fff0,asc);
        rect(sx+6.0f,sy+sh-6.0f,sw-12.0f,4.0f,0x0045d9e0,1.0f);
        rect(sx+18.0f,sy+sh-5.0f,sw-36.0f,2.0f,0x00e6fff0,0.88f);
      } else {
        rect(sx,sy,sw,sh,0x0014522a,0.85f);
        rect(sx+2.0f,sy+2.0f,sw-4.0f,sh-4.0f,0x0006100b,1.0f);
        rect(sx+4.0f,sy+4.0f,sw-8.0f,2.0f,0x001a7a38,0.30f);
        rect(sx+4.0f,sy+sh-6.0f,sw-8.0f,2.0f,0x00020503,0.95f);
        /* 未选中拨动开关（拨向下位暗槽）*/
        rect(sx+8.0f,sy+12.0f,10.0f,22.0f,0x00040906,1.0f);
        rect(sx+9.0f,sy+22.0f,8.0f,11.0f,0x000d2818,0.95f);
        float lw_t=txt_w(tab_lbl[k],isc);
        text_s(sx+22.0f+(92.0f-lw_t)*0.5f,sy+iy,tab_lbl[k],0x001a7a38,isc);
        rect(sx+10.0f,sy+sh-5.0f,sw-20.0f,2.0f,0x000c2216,0.90f);
      }
    }

    /* 中段状态遥测框 (x=940..1728) */
    {
      const float mx=940.0f, my=by+8.0f, mw=788.0f, mh=53.0f;
      rect(mx,my,mw,mh,0x0007120c,0.95f);
      rect(mx,my,mw,1.5f,0x001a7a38,0.85f);
      rect(mx,my+mh-1.5f,mw,1.5f,0x0045d9e0,0.55f);
      rect(mx,my,12.0f,3.0f,0x0045d9e0,0.95f); rect(mx,my,3.0f,12.0f,0x0045d9e0,0.95f);
      rect(mx+mw-12.0f,my,12.0f,3.0f,0x0033ff66,0.95f); rect(mx+mw-3.0f,my,3.0f,12.0f,0x0033ff66,0.95f);

      int pgi=(page>=0&&page<7)?page:0;
      rect(mx+14.0f,my+19.0f,10.0f,14.0f,0x0045d9e0,0.92f);
      text_s(mx+34.0f,my+15.0f,tab_desc[pgi],0x0045d9e0,0.74f);

      text_s(mx+310.0f,my+16.0f,"CRT-2048 // GLES2",0x001a7a38,0.68f);

      float la=0.45f+0.45f*bt_pulse;
      rect(mx+mw-200.0f,my+20.0f,10.0f,12.0f,0x0033ff66,la);
      text_s(mx+mw-180.0f,my+14.0f,"触摸切换页面",0x001a7a38,0.74f);
    }

    /* 右段频谱页脚框 (x=1738..2044，与频谱区对齐) */
    {
      const float rx=1738.0f, ry=by+8.0f, rw=306.0f, rh=53.0f;
      float avg_e=0.0f;
      for(int b=0;b<NBAR;b++) avg_e+=bar_lvl[b];
      avg_e/=(float)NBAR;
      rect(rx,ry,rw,rh,0x0007120c,0.95f);
      rect(rx,ry,rw,1.5f,0x001a7a38,0.85f);
      rect(rx,ry+rh-1.5f,rw,1.5f,0x0045d9e0,0.55f);
      rect(rx,ry,12.0f,3.0f,0x0033ff66,0.95f); rect(rx,ry,3.0f,12.0f,0x0033ff66,0.95f);
      rect(rx+rw-12.0f,ry,12.0f,3.0f,0x0045d9e0,0.95f); rect(rx+rw-3.0f,ry,3.0f,12.0f,0x0045d9e0,0.95f);

      text_s(rx+14.0f,ry+16.0f,"MIC-IN // 14-BAND FFT",0x001a7a38,0.66f);
      unsigned int ac=(avg_e>0.06f)?heat(avg_e*1.4f):0x000b1d13;
      rect(rx+rw-26.0f,ry+19.0f,12.0f,14.0f,ac,(avg_e>0.06f)?0.95f:0.85f);
      if(avg_e>0.06f) rect(rx+rw-23.5f,ry+22.0f,7.0f,8.0f,0x00e6fff0,0.45f);
    }
  }
}

#endif
/* ================= 平台层 ================= */
static GLuint mk_tex(int w,int h){
  GLuint t=0; glGenTextures(1,&t); glBindTexture(GL_TEXTURE_2D,t);
  glTexImage2D(GL_TEXTURE_2D,0,GL_LUMINANCE,w,h,0,GL_LUMINANCE,GL_UNSIGNED_BYTE,NULL);
  glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
  return t;
}
static void mk_fbo(GLuint*fo,GLuint*te,int w,int h){
  glGenTextures(1,te); glBindTexture(GL_TEXTURE_2D,*te);
  glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,w,h,0,GL_RGBA,GL_UNSIGNED_BYTE,NULL);
  glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
  glGenFramebuffers(1,fo); glBindFramebuffer(GL_FRAMEBUFFER,*fo);
  glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,*te,0);
  if(glCheckFramebufferStatus(GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE)
    fprintf(stderr,"fbo incomplete %dx%d\n",w,h);
  glBindFramebuffer(GL_FRAMEBUFFER,0);
}

static int drm_init(void){
  drm_fd=open(mp_cfg.drm_device,O_RDWR|O_CLOEXEC);
  if(drm_fd<0){perror("configured DRM device");return -1;}
  if(drmSetMaster(drm_fd)<0){ perror("DRM master unavailable; stop the conflicting display owner explicitly"); close(drm_fd); drm_fd=-1; return -1; }
  drmModeRes*res=drmModeGetResources(drm_fd);
  if(!res){fprintf(stderr,"no res\n");return -1;}
  drmModeConnector*conn=NULL;
  for(int i=0;i<res->count_connectors;i++){
    drmModeConnector*c=drmModeGetConnector(drm_fd,res->connectors[i]);
    if(c&&c->connection==DRM_MODE_CONNECTED&&c->count_modes>0){conn=c;break;}
    if(c)drmModeFreeConnector(c);
  }
  if(!conn){fprintf(stderr,"no conn\n");return -1;}
  conn_id=conn->connector_id; mode=conn->modes[0];
  if(mode.hdisplay!=PW || mode.vdisplay!=PH){
    fprintf(stderr,"Unsupported display mode: this release requires a native 1536x2048 panel\n");
    drmModeFreeConnector(conn); drmModeFreeResources(res);
    drmDropMaster(drm_fd); close(drm_fd); drm_fd=-1; return -1;
  }
  drmModeEncoder*e=drmModeGetEncoder(drm_fd,conn->encoder_id);
  if(e){crtc_id=e->crtc_id;drmModeFreeEncoder(e);}
  if(!crtc_id&&res->count_crtcs)crtc_id=res->crtcs[0];
  printf("drm: conn=%u crtc=%u %dx%d @%dHz\n",conn_id,crtc_id,mode.hdisplay,mode.vdisplay,mode.vrefresh);
  drmModeFreeConnector(conn); drmModeFreeResources(res);
  return 0;
}

static int egl_init(void){
  gbm=gbm_create_device(drm_fd);
  if(!gbm){fprintf(stderr,"gbm fail\n");return -1;}
  gsurf=gbm_surface_create(gbm,mode.hdisplay,mode.vdisplay,GBM_FORMAT_XRGB8888,
                           GBM_BO_USE_SCANOUT|GBM_BO_USE_RENDERING);
  if(!gsurf){fprintf(stderr,"gbsurf fail\n");return -1;}
  PFNEGLGETPLATFORMDISPLAYEXTPROC gp=(PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
  if(!gp){fprintf(stderr,"no gp\n");return -1;}
  edpy=gp(EGL_PLATFORM_GBM_KHR,gbm,NULL);
  if(!eglInitialize(edpy,NULL,NULL)){fprintf(stderr,"egl init fail\n");return -1;}
  eglBindAPI(EGL_OPENGL_ES_API);
  EGLint ca[]={EGL_SURFACE_TYPE,EGL_WINDOW_BIT,EGL_RED_SIZE,8,EGL_GREEN_SIZE,8,EGL_BLUE_SIZE,8,
    EGL_ALPHA_SIZE,8,EGL_DEPTH_SIZE,0,EGL_RENDERABLE_TYPE,EGL_OPENGL_ES2_BIT,EGL_NONE};
  EGLConfig cfg; EGLint n=0;
  if(!eglChooseConfig(edpy,ca,&cfg,1,&n)||n<1){fprintf(stderr,"no cfg\n");return -1;}
  esurf=eglCreateWindowSurface(edpy,cfg,gsurf,NULL);
  EGLint cx[]={EGL_CONTEXT_CLIENT_VERSION,2,EGL_NONE};
  ectx=eglCreateContext(edpy,cfg,EGL_NO_CONTEXT,cx);
  if(!eglMakeCurrent(edpy,esurf,esurf,ectx)){fprintf(stderr,"mc fail\n");return -1;}
  /* KMS page-flip events are the sole display clock; avoid EGL throttling. */
  if(!eglSwapInterval(edpy,0)) fprintf(stderr,"eglSwapInterval(0): %x\n",eglGetError());
  {
    EGLint w=0,h=0,cfgf=0;
    eglQuerySurface(edpy,esurf,EGL_WIDTH,&w);
    eglQuerySurface(edpy,esurf,EGL_HEIGHT,&h);
    eglGetConfigAttrib(edpy,cfg,EGL_NATIVE_RENDERABLE,&cfgf);
    EGLint rb=0,gb=0,bb=0,ab=0;
    eglGetConfigAttrib(edpy,cfg,EGL_RED_SIZE,&rb);
    eglGetConfigAttrib(edpy,cfg,EGL_GREEN_SIZE,&gb);
    eglGetConfigAttrib(edpy,cfg,EGL_BLUE_SIZE,&bb);
    eglGetConfigAttrib(edpy,cfg,EGL_ALPHA_SIZE,&ab);
    printf("ESURF: %dx%d  cfg RGBA=%d%d%d%d  native=%d\n",w,h,rb,gb,bb,ab,cfgf);
  }
  printf("GL: %s\n",(const char*)glGetString(GL_RENDERER));
  return 0;
}

static int cap_at=-1; static int cap_frame=0;
static int cap_all=0;
static int capture_enabled=0;
static void capture_bo_n(struct gbm_bo*bo,uint32_t w,uint32_t h,int idx);
static void capture_bo(struct gbm_bo*bo,uint32_t w,uint32_t h){
  /* Unsupported legacy integration: intentionally unavailable in this release. */
  (void)bo; (void)w; (void)h; return;
}
static void capture_bo_n(struct gbm_bo*bo,uint32_t w,uint32_t h,int idx){
  /* Unsupported legacy integration: intentionally unavailable in this release. */
  (void)bo; (void)w; (void)h; (void)idx; return;
}
static int flip_pending=0;
static long flip_ok=0, flip_busy=0;
static struct gbm_bo *scanout_bo=NULL;
static struct gbm_bo *queued_bo=NULL;
static uint32_t gbm_seen_handle[8];
static int gbm_seen_count=0;
static void flip_handler(int fd,unsigned s,unsigned us,unsigned uus,void*d){
  (void)fd; (void)d; flip_pending=0; perf_flip_event(s,us,uus);
  /* The new BO is now scanning out: the previous scanout BO is safe to retire. */
  if(queued_bo){
    if(scanout_bo) gbm_surface_release_buffer(gsurf,scanout_bo);
    scanout_bo=queued_bo; queued_bo=NULL;
  }
}

static uint32_t fb_cache_h[8], fb_cache_id[8]; static int fb_cache_n=0;
static uint32_t fb_for_bo(struct gbm_bo*bo,uint32_t w,uint32_t h,uint32_t stride){
  uint32_t handle=gbm_bo_get_handle(bo).u32;
  for(int i=0;i<fb_cache_n;i++) if(fb_cache_h[i]==handle) return fb_cache_id[i];
  uint32_t id=0;
  if(drmModeAddFB(drm_fd,w,h,24,32,stride,handle,&id)<0) return 0;
  if(fb_cache_n<8){fb_cache_h[fb_cache_n]=handle;fb_cache_id[fb_cache_n]=id;fb_cache_n++;}
  return id;
}

static long long perf_ns(void){
  struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t);
  return (long long)t.tv_sec*1000000000LL+(long long)t.tv_nsec;
}
static int flip_drain(int timeout_ms){
  if(!flip_pending) return 1;
  drmEventContext ev={0}; ev.version=2; ev.page_flip_handler=flip_handler;
  long long deadline=perf_ns()+2000000000LL;
  while(flip_pending){
    struct pollfd pfd={.fd=drm_fd,.events=POLLIN};
    int rc=poll(&pfd,1,timeout_ms);
    if(rc<0 && errno==EINTR) continue;
    if(rc<0 || (rc>0 && (pfd.revents&(POLLERR|POLLHUP|POLLNVAL)))){
      fprintf(stderr,"DRM event fd failed; restarting display process\n"); exit(1);
    }
    if(rc>0 && (pfd.revents&POLLIN) && drmHandleEvent(drm_fd,&ev)<0){
      fprintf(stderr,"DRM event dispatch failed\n"); exit(1);
    }
    if(!timeout_ms) return !flip_pending;
    if(perf_ns()>=deadline && flip_pending){
      /* Do not release scanout/pending BOs on timeout; process teardown lets
         KMS own their lifetime and systemd can reopen/reinitialize safely. */
      fprintf(stderr,"DRM page-flip timed out; restarting display process\n"); exit(1);
    }
  }
  return 1;
}
static void flip_retire(void){
  if(!flip_pending && queued_bo){
    if(scanout_bo) gbm_surface_release_buffer(gsurf,scanout_bo);
    scanout_bo=queued_bo; queued_bo=NULL;
  }
}
static long long present_prepare_wait_ns=0;
static void present_prepare(void){
  present_prepare_wait_ns=0;
  if(flip_pending && !gbm_surface_has_free_buffers(gsurf)){
    long long t=perf_ns(); flip_drain(100); flip_retire();
    present_prepare_wait_ns=perf_ns()-t;
  }
  static long sample=0; sample++;
  if((sample%120)==0){
    FILE*f=fopen(mp_runtime_file("bo.txt"),"w");
    if(f){ fprintf(f,"unique_bo=%d free=%d scanout=%u queued=%u\n",
      gbm_seen_count,gbm_surface_has_free_buffers(gsurf),
      scanout_bo?gbm_bo_get_handle(scanout_bo).u32:0U,
      queued_bo?gbm_bo_get_handle(queued_bo).u32:0U); fclose(f); }
  }
}
static void present(void){
  long long ptw0=perf_ns();
  long long ptw1=ptw0;
  long long pt0=perf_ns();
  EGLBoolean ok=eglSwapBuffers(edpy,esurf);
  long long pt1=perf_ns();
  static int once=0;
  if(!once){ printf("swap=%d eglErr=%x glErr=%x\n",(int)ok,eglGetError(),glGetError()); once=1; }
  struct gbm_bo*bo=gbm_surface_lock_front_buffer(gsurf);
  long long pt2=perf_ns();
  if(!bo) return;
  cap_frame++;
  if(cap_req){ cap_req=0; capture_bo(bo,gbm_bo_get_width(bo),gbm_bo_get_height(bo)); }
  if(cap_at>0 && cap_frame>=cap_at){ capture_bo(bo,gbm_bo_get_width(bo),gbm_bo_get_height(bo)); if(!cap_all) cap_at=-1; }
  uint32_t bh=gbm_bo_get_handle(bo).u32;
  int known=0; for(int i=0;i<gbm_seen_count;i++) if(gbm_seen_handle[i]==bh) known=1;
  if(!known && gbm_seen_count<8) gbm_seen_handle[gbm_seen_count++]=bh;
  uint32_t fb=fb_for_bo(bo,gbm_bo_get_width(bo),gbm_bo_get_height(bo),gbm_bo_get_stride(bo));
  long long pt3=perf_ns();
  if(!fb){ gbm_surface_release_buffer(gsurf,bo); return; }

  /* Let the GPU render into the spare third BO while the previous flip scans
     out. Drain only after acquisition, then retire the old scanout safely. */
  if(flip_pending) flip_drain(100);
  long long pt4=perf_ns();
  flip_retire();
  long long pt5=perf_ns();

#ifdef NOPFLIP
  if(drmModeSetCrtc(drm_fd,crtc_id,fb,0,0,&conn_id,1,&mode)==0){
    if(scanout_bo) gbm_surface_release_buffer(gsurf,scanout_bo);
    scanout_bo=bo;
  } else gbm_surface_release_buffer(gsurf,bo);
  flip_pending=0;
#else
  flip_pending=1;
  int flip_rc=drmModePageFlip(drm_fd,crtc_id,fb,DRM_MODE_PAGE_FLIP_EVENT,NULL);
  if(flip_rc<0){
    static int w=0;
    if(w<5){ FILE*fe=fopen(mp_runtime_file("fliperr.txt"),"a"); if(fe){ fprintf(fe,"errno=%d %s\n",errno,strerror(errno)); fclose(fe);} w++; }
    flip_busy++; flip_pending=0;
    /* No flip is pending here; modeset is the safe recovery path. */
    if(drmModeSetCrtc(drm_fd,crtc_id,fb,0,0,&conn_id,1,&mode)==0){
      if(scanout_bo) gbm_surface_release_buffer(gsurf,scanout_bo);
      scanout_bo=bo;
    } else gbm_surface_release_buffer(gsurf,bo);
  } else {
    flip_ok++;
    perf_note_submit((uint64_t)perf_ns());
    queued_bo=bo;
  }
  if((flip_ok+flip_busy)%300==0){
    FILE*fs2=fopen(mp_runtime_file("flipstat.txt"),"w");
    if(fs2){ fprintf(fs2,"ok=%ld fail=%ld\n",flip_ok,flip_busy); fclose(fs2); }
  }
#endif
  long long pt6=perf_ns();
  {
    static long long s_pre=0,s_swap=0,s_lock=0,s_fb=0,s_wait=0,s_retire=0,s_flip=0;
    static int pn=0;
    s_pre+=present_prepare_wait_ns+(ptw1-ptw0); s_swap+=pt1-pt0; s_lock+=pt2-pt1; s_fb+=pt3-pt2;
    s_wait+=pt4-pt3; s_retire+=pt5-pt4; s_flip+=pt6-pt5;
    if(++pn>=30){
      FILE*pf=fopen(mp_runtime_file("present.txt"),"w");
      if(pf){ fprintf(pf,"prewait=%.3fms swap=%.3fms lock=%.3fms fb=%.3fms eventwait=%.3fms retire=%.3fms flip=%.3fms total=%.3fms\n",
        s_pre/30000000.0,s_swap/30000000.0,s_lock/30000000.0,s_fb/30000000.0,s_wait/30000000.0,s_retire/30000000.0,s_flip/30000000.0,
        (s_pre+s_swap+s_lock+s_fb+s_wait+s_retire+s_flip)/30000000.0); fclose(pf); }
      pn=0; s_pre=s_swap=s_lock=s_fb=s_wait=s_retire=s_flip=0;
    }
  }
}



/* No charger write path: limits can outlive the process or a power failure. */

/* ---------- 数据线程 ---------- */
static void probe_servers(void){
  /* Unsupported legacy integration: intentionally unavailable in this release. */
  return;
}

static void* srv_thread(void*arg){
  (void)arg;
  /* Local monitoring only. There are deliberately no remote targets or SSH
   * execution paths in the first public release. */
  for(;;){
    read_vol(); read_svc();
    FILE*ps=popen("timeout 3 ps -eo comm,pcpu,rss --sort=-pcpu --no-headers 2>/dev/null | head -6","r");
    int n=0;
    if(ps){
      char line[128];
      while(n<6&&fgets(line,sizeof line,ps)){
        char nm[32]=""; float cp=0; long rss=0;
        if(sscanf(line,"%31s %f %ld",nm,&cp,&rss)==3 && strcmp(nm,"ps")){
          pthread_mutex_lock(&srv_lk);
          snprintf(top_txt[n],sizeof top_txt[n],"%s",nm);
          top_cpu[n]=cp; top_mem[n]=(int)(rss/1024);
          pthread_mutex_unlock(&srv_lk);
          n++;
        }
      }
      pclose(ps);
    }
    pthread_mutex_lock(&srv_lk); top_n=n; pthread_mutex_unlock(&srv_lk);
    long light=0;
    if(rl("/sys/bus/iio/devices/iio:device0/in_illuminance_raw",&light)==0) als_raw=(int)light;
    /* Every sysfs write, including restoration, requires explicit opt-in. */
    if(mp_cfg.enable_hardware_control){
      if(auto_bright){
        int target=(als_raw<200)?50:(als_raw<800)?110:(als_raw<2500)?180:255;
        long current=255;
        if(rl(BL_FILE,&current)==0 && abs((int)current-target)>12){
          FILE*fp=fopen(BL_FILE,"w");
          if(fp){ fprintf(fp,"%d\n",target); fclose(fp); bl=target; }
        }
      }
    }
    sleep(10);
  }
  return NULL;
}

/* ---------- 交互 ---------- */
static int tfd=-1;
static int classify(double ax,double ay){
  if(fabs(ax)>=fabs(ay)){ if(fabs(ax)<0.55) return -1; return ax<0?1:3; }
  else { if(fabs(ay)<0.55) return -1; return ay<0?0:2; }
}
static void poll_orient(void){
  long ax,ay,az;
  if(rl(ACCEL_DIR "in_accel_x_raw",&ax)||rl(ACCEL_DIR "in_accel_y_raw",&ay)||
     rl(ACCEL_DIR "in_accel_z_raw",&az)) return;
  double m=sqrt((double)ax*ax+(double)ay*ay+(double)az*az);
  if(m<1000.0) return;
  int o=classify(ax/m,ay/m);
  if(o<0) return;
  static int cand=-1,stable=0;
  static int cur=1;
  if(o!=cur){
    if(o==cand){ if(++stable>=3){ cur=o; stable=0; cand=-1;
        const float PI=3.14159265f, S=0.75f;
        if(o==1){ g_ang_t=PI*0.5f;  g_scale_t=1.0f; }   /* 横屏（基准） */
        else if(o==3){ g_ang_t=-PI*0.5f; g_scale_t=1.0f; } /* 反向横屏 */
        else if(o==0){ g_ang_t=0.0f;  g_scale_t=S; }    /* 竖屏 A */
        else { g_ang_t=PI;            g_scale_t=S; }    /* 竖屏 B */
      } }
    else { cand=o; stable=1; }
  } else { cand=-1; stable=0; }
}
static void set_volume_pct(int pct){
  if(!mp_cfg.enable_hardware_control) return;
  if(pct<0)pct=0; if(pct>100)pct=100;
  char c[160];
  snprintf(c,sizeof c,"timeout 3 amixer -c 0 sset SoftMaster %d%% >/dev/null 2>&1",pct);
  system(c);
}
static void set_bright(int delta){
  if(!mp_cfg.enable_hardware_control) return;
  long v=100;
  if(rl(BL_FILE,&v)!=0) return;
  v+=delta; if(v<1)v=1; if(v>255)v=255;
  FILE*fp=fopen(BL_FILE,"w");
  if(fp){ fprintf(fp,"%ld\n",v); fclose(fp); }
  bl=(int)v;
}
static int handle_tap(float lx,float ly){
  int col=(int)(lx/16.0f), row=(int)(ly/32.0f);
  /* Input coordinates are not retained in a log. */
  if(col<0)col=0; if(col>=COLS)col=COLS-1;
  if(row<0)row=0; if(row>=ROWS)row=ROWS-1;
  if(row>=ROWS-3){
    if(col<10) page=0; else if(col<18) page=1; else if(col<26) page=2; else if(col<34) page=3; else if(col<42) page=4; else if(col<50) page=5; else if(col<58) page=6;
    return 1;
  }
  /* Reserved integration pages are display-only and cannot queue actions. */
  if(page==3 || page==4 || page==5) return 0;
  int c0=(int)(lx/16.0f), r0=(int)(ly/32.0f);
  if(page==2){
    if(!mp_cfg.enable_hardware_control) return 0;
    /* 亮度按钮：绘制 x=64..208 / 304..448, y=224..320 (row 7..9, 留 1 行余量 6..10) */
    if(r0>=6&&r0<=10){
      if(c0>=4&&c0<=13){ set_bright(-20); return 1; }
      if(c0>=19&&c0<=28){ set_bright(+20); return 1; }
    }
    /* 自动亮度开关：绘制 x=64..224, y=672..768 (row 21..23, 留 1 行余量 20..24) */
    if(r0>=20&&r0<=24&&c0>=4&&c0<=14){ auto_bright=!auto_bright; cfg_save(); return 1; }
    /* Charging controls are unavailable; this area has no write action. */

    /* 城市切换：绘制 x=64..224 / 304..464, y=1312..1408 (row 41..43, 留 1 行余量 40..44) */
    if(r0>=40&&r0<=44){
      if(c0>=4&&c0<=14){ city_set(city_idx-1); return 1; }
      if(c0>=19&&c0<=29){ city_set(city_idx+1); return 1; }
    }

    /* 音量按钮：绘制 x=64..208 / 304..448, y=416..512 (row 13..15, 留 1 行余量 12..16) */
    if(r0>=12&&r0<=16){
      if(c0>=4&&c0<=13){ set_volume_pct((vol<0?100:vol)-20); read_vol(); return 1; }
      if(c0>=19&&c0<=28){ set_volume_pct((vol<0?100:vol)+20); read_vol(); return 1; }
    }
  }

  return 0;
}


/* ---------- 远程控制管道（FIFO）---------- */
#define CTL_FIFO mp_runtime_file("control")
static int ctl_fd=-1;

static void ctl_init(void){
  if(!mp_cfg.enable_control_fifo) return;
  ctl_fd=mipad_open_control_fifo(mp_runtime_fd);
  if(ctl_fd<0) perror("private control FIFO");
}

/* 每帧调用：读取命令
   命令格式:
     tap X Y     逻辑坐标点击
     page N      切页
     quit        退出（调试用）
*/
static int ctl_poll(void){
  if(!mp_cfg.enable_control_fifo || ctl_fd<0) return 0;
  char buf[512];
  ssize_t n=read(ctl_fd,buf,sizeof buf-1);
  if(n<=0) return 0;
  buf[n]=0;
  int need=0;
  char*save=NULL;
  for(char*line=strtok_r(buf,"\n",&save);line;line=strtok_r(NULL,"\n",&save)){
    int x,y,pg; float offset;
    if(sscanf(line,"benchscroll %d",&pg)==1){
      if(pg<0) pg=0; if(pg>120) pg=120;
      bench_scroll_until=nowms()+(long long)pg*1000; need=1;
    }else if(sscanf(line,"scroll %f",&offset)==1){
      scroll_by(offset); need=1;
    }else if(sscanf(line,"tap %d %d",&x,&y)==2){
      if(x>=0 && x<LW && y>=0 && y<LH && handle_tap((float)x,(float)y)) need=1;
    }else if(sscanf(line,"page %d",&pg)==1){
      if(pg>=0 && pg<7){ page=pg; need=1; }
    }else if(sscanf(line,"crt %d",&pg)==1){ g_crt_on=(pg!=0); need=1;
    }else if(sscanf(line,"direct %d",&pg)==1){ g_direct=(pg!=0); need=1;
    }else if(sscanf(line,"fast %d",&pg)==1){ g_fast_scroll=(pg!=0); scroll_bg_valid=0; need=1;
    }else if(sscanf(line,"boost %d",&pg)==1){ g_boost=(pg!=0);
    }else if(!strcmp(line,"quit")){ exit(0); }
    /* No media, account, network or screenshot command is accepted. */
  }
  return need;
}

/* Evdev SYN_REPORT state machine and pixel-based list scrolling. */
#include "mipad-input.h"


/* ================= 主程序 ================= */
#define GW 384
#define GH 512
static GLuint qbuf=0;
static GLuint blur_u_tex=-1,blur_u_dir=-1, post_u_scene=-1,post_u_glow=-1, bright_u_tex=-1, post_u_ca=-1;
static GLint post_u_crt=-1, post_u_gamt=-1;

static void fs_quad(void){
  static int dbg=0;
  static const float v[8]={-1,-1, 1,-1, -1,1, 1,1};
  if(!qbuf){
    glGenBuffers(1,&qbuf);
    glBindBuffer(GL_ARRAY_BUFFER,qbuf);
    glBufferData(GL_ARRAY_BUFFER,sizeof v,v,GL_STATIC_DRAW);
  } else glBindBuffer(GL_ARRAY_BUFFER,qbuf);
  glDisableVertexAttribArray(1);
  glDisableVertexAttribArray(2);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0,2,GL_FLOAT,GL_FALSE,0,0);
  if(!dbg){
    GLint cur=0; glGetIntegerv(GL_CURRENT_PROGRAM,&cur);
    GLint vp[4]={0,0,0,0}; glGetIntegerv(GL_VIEWPORT,vp);
    GLint rb=0; glGetIntegerv(GL_RENDERBUFFER_BINDING,&rb);
    GLint fb=0; glGetIntegerv(GL_FRAMEBUFFER_BINDING,&fb);
    GLint ea0=0; glGetVertexAttribiv(0,GL_VERTEX_ATTRIB_ARRAY_ENABLED,&ea0);
    GLint buf=0; glGetIntegerv(GL_ARRAY_BUFFER_BINDING,&buf);
    printf("FSQ: prog=%d qbuf=%u vp=%d,%d,%d,%d fb=%d ea0=%d abuf=%d err=%x\n",
      cur,qbuf,vp[0],vp[1],vp[2],vp[3],fb,ea0,buf,glGetError());
    dbg=1;
  }
  glDrawArrays(GL_TRIANGLE_STRIP,0,4);
  static int dbg2=0;
  if(!dbg2){ printf("FSQ draw err=%x\n",glGetError()); dbg2=1; }
}

static void upload_atlas(void){
  if(!atlas_dirty) return;
  glBindTexture(GL_TEXTURE_2D,atl_tex);
  /* GLES2 has no UNPACK_ROW_LENGTH; a full-width dirty band stays contiguous. */
  if(atlas_dirty_y1>atlas_dirty_y0)
    glTexSubImage2D(GL_TEXTURE_2D,0,0,atlas_dirty_y0,ATLAS,atlas_dirty_y1-atlas_dirty_y0,
      GL_LUMINANCE,GL_UNSIGNED_BYTE,atlas_bits+(size_t)atlas_dirty_y0*ATLAS);
  atlas_dirty=0; atlas_dirty_y0=ATLAS; atlas_dirty_y1=0;
}
static void scroll_bg_init(void){
  if(scroll_bg_tex) return;
  glGenTextures(1,&scroll_bg_tex);
  glBindTexture(GL_TEXTURE_2D,scroll_bg_tex);
  glTexImage2D(GL_TEXTURE_2D,0,GL_RGB,PW,PH,0,GL_RGB,GL_UNSIGNED_BYTE,NULL);
  glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
}
static void scroll_bg_capture(void){
  scroll_bg_init();
  if(scroll_bg_tex){
    glBindTexture(GL_TEXTURE_2D,scroll_bg_tex);
    glCopyTexSubImage2D(GL_TEXTURE_2D,0,0,0,0,0,PW,PH);
    scroll_bg_valid=1; scroll_bg_page=page; scroll_bg_last_ms=nowms();
  }
}
static void scroll_bg_draw(void){
  glDisable(GL_SCISSOR_TEST);
  glBindFramebuffer(GL_FRAMEBUFFER,0); glViewport(0,0,PW,PH);
  glDisable(GL_BLEND); glUseProgram(prog_post);
  glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D,scroll_bg_tex);
  glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D,glow_tex[0]);
  glUniform1i(post_u_scene,0); glUniform1i(post_u_glow,1);
  glUniform1f(post_u_ca,0.0f); glUniform1f(post_u_crt,0.0f); glUniform1f(post_u_gamt,0.0f);
  fs_quad(); glEnable(GL_BLEND);
}
/* Scissor rectangles for pixel-fast touch scrolling. */
static void scroll_bg_clip(int p){
  glEnable(GL_SCISSOR_TEST);
  if(p==5){
    /* logical x=24..568, y=162..1410 -> native panel x=126..1374, y=24..568 */
    glScissor(126,PH-568,1248,544);
  }else{
    /* logical x=38..754, y=1080..1450 -> native panel x=86..456, y=38..754 */
    glScissor(86,PH-754,370,716);
  }
  glClearColor(0.008f,0.014f,0.010f,1.0f);
  glClear(GL_COLOR_BUFFER_BIT);
}



int main(void){
  setvbuf(stdout,NULL,_IONBF,0);
  umask(0077);
  char config_error[192];
  if(mipad_config_load(&mp_cfg,mipad_config_getenv,NULL,config_error,sizeof config_error)<0){
    fprintf(stderr,"Configuration error: %s\n",config_error); return 1;
  }
  mp_state_fd=mipad_open_private_dir(mp_cfg.state_dir);
  if(mp_state_fd<0){ perror("private state directory (must exist, owned by this user, mode 0700)"); return 1; }
  mp_runtime_fd=mipad_open_private_dir(mp_cfg.runtime_dir);
  if(mp_runtime_fd<0){ perror("private runtime directory (must exist, owned by this user, mode 0700)"); close(mp_state_fd); return 1; }
  if(access(FONT,R_OK)<0){ perror("configured font"); return 1; }
  if(mp_cfg.enable_weather){
    wx_lat=(float)mp_cfg.weather_latitude; wx_lon=(float)mp_cfg.weather_longitude;
    wx_manual=1;
    snprintf(wx_city,sizeof wx_city,"Configured location");
  }
  if(drm_init()<0) return 1;
  if(egl_init()<0) return 1;

  /* 程序 */
  prog_txt=glCreateProgram();
  glAttachShader(prog_txt,mk(GL_VERTEX_SHADER,VS_TXT));
  glAttachShader(prog_txt,mk(GL_FRAGMENT_SHADER,FS_TXT));
  glBindAttribLocation(prog_txt,0,"a_pos");
  glBindAttribLocation(prog_txt,1,"a_uv");
  glBindAttribLocation(prog_txt,2,"a_col");
  glLinkProgram(prog_txt);
  txt_a_pos=0; txt_a_uv=1; txt_a_col=2;
  txt_u_tex=glGetUniformLocation(prog_txt,"u_tex");
  txt_u_cos=glGetUniformLocation(prog_txt,"u_cos");
  txt_u_sin=glGetUniformLocation(prog_txt,"u_sin");
  txt_u_scale=glGetUniformLocation(prog_txt,"u_scale");
  txt_u_shift=glGetUniformLocation(prog_txt,"u_shift");

  prog_blur=glCreateProgram();
  glAttachShader(prog_blur,mk(GL_VERTEX_SHADER,VS_QUAD));
  glAttachShader(prog_blur,mk(GL_FRAGMENT_SHADER,FS_BLUR));
  glBindAttribLocation(prog_blur,0,"a_pos");
  glLinkProgram(prog_blur);
  blur_u_tex=glGetUniformLocation(prog_blur,"u_tex");
  blur_u_dir=glGetUniformLocation(prog_blur,"u_dir");

  GLuint prog_bright=glCreateProgram();
  glAttachShader(prog_bright,mk(GL_VERTEX_SHADER,VS_QUAD));
  glAttachShader(prog_bright,mk(GL_FRAGMENT_SHADER,FS_BRIGHT));
  glBindAttribLocation(prog_bright,0,"a_pos");
  glLinkProgram(prog_bright);
  bright_u_tex=glGetUniformLocation(prog_bright,"u_tex");

  prog_post=glCreateProgram();
  glAttachShader(prog_post,mk(GL_VERTEX_SHADER,VS_QUAD));
  glAttachShader(prog_post,mk(GL_FRAGMENT_SHADER,FS_POST));
  glBindAttribLocation(prog_post,0,"a_pos");
  glLinkProgram(prog_post);
  post_u_scene=glGetUniformLocation(prog_post,"u_scene");
  post_u_glow=glGetUniformLocation(prog_post,"u_glow");
  post_u_ca=glGetUniformLocation(prog_post,"u_ca");
  post_u_crt=glGetUniformLocation(prog_post,"u_crt");
  post_u_gamt=glGetUniformLocation(prog_post,"u_gamt");

  glGenBuffers(1,&vbo);            /* 关键：必须分配 VBO 名字 */
  printf("vbo=%u\n",vbo);
  atlas_init();
  atl_tex=mk_tex(ATLAS,ATLAS);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);

  {
    GLint ls=0; glGetProgramiv(prog_txt,GL_LINK_STATUS,&ls);
    printf("prog_txt=%u link=%d u_tex=%d u_cos=%d u_sin=%d u_scale=%d atl_tex=%u\n",
           prog_txt,ls,txt_u_tex,txt_u_cos,txt_u_sin,txt_u_scale,atl_tex);
    GLint ls2=0; glGetProgramiv(prog_post,GL_LINK_STATUS,&ls2);
    GLint ls3=0; glGetProgramiv(prog_blur,GL_LINK_STATUS,&ls3);
    printf("prog_post=%u link=%d  prog_blur=%u link=%d glErr=%x\n",
           prog_post,ls2,prog_blur,ls3,glGetError());
  }
  mk_fbo(&scene_fbo,&scene_tex,PW,PH);
  printf("scene_fbo=%u tex=%u\n",scene_fbo,scene_tex);
  mk_fbo(&glow_fbo[0],&glow_tex[0],GW,GH);
  mk_fbo(&glow_fbo[1],&glow_tex[1],GW,GH);
  printf("init done\n");

  /* Remote integration is not initialized by the public build. */
  self_load();
  cfg_load();
  soc_load();
  wx_load();
  printf("step: data start\n");
  read_cpu(); read_mem(); read_disk(); read_temps(); read_vol(); read_svc();
  printf("step: data done\n");
  pthread_t th; pthread_create(&th,NULL,srv_thread,NULL);
  pthread_t ath; if(mp_cfg.enable_microphone) pthread_create(&ath,NULL,audio_thread,NULL);
  pthread_t sth; pthread_create(&sth,NULL,sensor_thread,NULL);
  pthread_t wth; if(mp_cfg.enable_weather) pthread_create(&wth,NULL,weather_thread,NULL);
  /* No WiFi management, SSH, online music/video, account or asset workers. */
  if(TOUCH_DEV[0] && touch_init()<0) fprintf(stderr,"Configured touch device is unavailable or incompatible\n");
  ctl_init();
  { const char*pe=getenv("PAGE"); if(pe){ int pg=atoi(pe); if(pg>=0&&pg<7) page=pg; } }
  printf("step: thread started\n");

  /* Captures are deliberately unavailable in the first public release. */
  cap_at=-1; cap_all=0; cap_req=0;
  long long t_last=nowms(), t_draw=t_last;
  int frames=0; float fps=0;

  for(;;){
    long long frame_begin_ns=perf_ns();
    perf_frame_start((uint64_t)frame_begin_ns);
    long long now=frame_begin_ns/1000000LL;
    float dt=(float)(now-t_last)/1000.0f; if(dt<=0)dt=0.001f; if(dt>0.5f)dt=0.5f;
    t_last=now;

    /* 抖动特效已停用（阈值过低会误触发） */
    g_ca = 0.0022f;
    /* 角度与缩放平滑过渡 */
    {
      float d=g_ang_t-g_ang;
      if(fabsf(d)>0.002f) g_ang+=d*0.16f; else g_ang=g_ang_t;
      float ds=g_scale_t-g_scale;
      if(fabsf(ds)>0.002f) g_scale+=ds*0.16f; else g_scale=g_scale_t;
      g_cos=cosf(g_ang); g_sin=sinf(g_ang);
    }

    static long long t_orient=0;
    if(now-t_orient>=300){ t_orient=now; poll_orient(); }
    int need_redraw=0;
    poll_touch(&need_redraw);
    if(touch_ui_sample_ns>0) perf_note_input((uint64_t)touch_ui_sample_ns);
    if(ctl_poll()) need_redraw=1;
    if(now<bench_scroll_until && !g_touch_down){
      float limit=page==5?(float)(bv_cnt>13?bv_cnt-13:0)*96.0f:
                    (float)(song_cnt>5?song_cnt-5:0)*74.0f;
      if(limit>0){
        float phase=(float)(now%5000LL)/5000.0f;
        float offset=limit*(0.5f-0.5f*cosf(phase*6.283185307f));
        float current=page==5?bv_spx:mu_off*74.0f;
        scroll_by(offset-current); need_redraw=1;
      }
    }
    /* 松手惯性使用与帧率无关的指数衰减。 */
    float _old_scroll=page==5?bv_spx:mu_off;
    scroll_tick(dt);
    if((page==5?bv_spx:mu_off)!=_old_scroll) need_redraw=1;
    present_prepare();

    {
      static long long t_hist=0;
      if(now-t_hist>=1000){
        t_hist=now;
        double tot=0; for(int i=0;i<ncpu;i++) tot+=cpu_pct[i];
        tot/=ncpu;
        pthread_mutex_lock(&srv_lk);
        gpu_sample();
        if(hist_n<HISTN) cpu_hist[hist_n++]=tot;
        else { memmove(cpu_hist,cpu_hist+1,(HISTN-1)*sizeof(double)); cpu_hist[HISTN-1]=tot; }
        pthread_mutex_unlock(&srv_lk);
      }
    }
    {
      static long long t_bat=0;
      if(now-t_bat>=30000){
        t_bat=now;
        pthread_mutex_lock(&srv_lk);
        int st = bat_mode;
        if(bat_n<BHIST){ bat_hist[bat_n]=soc_pct; bat_state[bat_n]=st; bat_n++; }
        else {
          memmove(bat_hist,bat_hist+1,(BHIST-1)*sizeof(double));
          memmove(bat_state,bat_state+1,(BHIST-1)*sizeof(int));
          bat_hist[BHIST-1]=soc_pct; bat_state[BHIST-1]=st;
        }
        pthread_mutex_unlock(&srv_lk);
      }
      static long long t_save=0;
      if(now-t_save>=60000){
        t_save=now; self_save(); soc_save();
        soc_log(bat_volt,(long)(bat_pwr*1000000.0/(bat_volt>0.1?bat_volt:3.8)));
      }
    }
    {
      static long long t_shift=0; static int si=0;
      if(now-t_shift>=90000){
        t_shift=now;
        static const float ox[8]={0,1,2,1,0,-1,-2,-1};
        static const float oy[8]={0,1,0,-1,-2,-1,0,1};
        si=(si+1)&7;
        g_shift_x=ox[si]; g_shift_y=oy[si];
      }
    }
    if(now-t_draw>=200){
      t_draw=now;
      read_cpu(); read_mem(); read_net(); read_disk(); read_temps();
    }

    /* A GBM buffer is never returned while it is scanning out.  With the
       scanout lifetime fixed, CRT-off can safely skip the scene/post pass. */
    int use_post=g_crt_on || !g_direct;
    int fast_candidate=g_fast_scroll && g_direct && !g_crt_on && page==5 &&
      (g_touch_down || fabsf(scroll_vel)>0.015f || now<bench_scroll_until);
    int fast_active=fast_candidate && scroll_bg_valid && scroll_bg_page==page;
    int cache_due=g_fast_scroll && g_direct && !g_crt_on && page==5 &&
      !fast_candidate && !fast_active && !g_touch_down && fabsf(scroll_vel)<=0.015f &&
      (scroll_bg_page!=page || now-scroll_bg_last_ms>1000);
    long long _pn0=perf_ns();
    long long _t0=nowms();
    if(fast_active){
      scroll_bg_draw();
      scroll_bg_clip(page);
    }else{
      glDisable(GL_SCISSOR_TEST);
      glBindFramebuffer(GL_FRAMEBUFFER,use_post?scene_fbo:0);
      glViewport(0,0,PW,PH);
      glClearColor(0.008f,0.014f,0.010f,1.0f);
      glClear(GL_COLOR_BUFFER_BIT);
    }
    draw_scene(dt);
    long long _pn1=perf_ns();
    long long _t1=nowms();
    upload_atlas();
    flush();
    if(fast_active) glDisable(GL_SCISSOR_TEST);
    long long _pn2=perf_ns();
    long long _t2=nowms();
    if(fast_active) glDisable(GL_SCISSOR_TEST);
    /* Cache the local scene only after its text has been flushed. */
    if(cache_due && !g_touch_down && fabsf(scroll_vel)<0.015f && !use_post){
      glDisable(GL_SCISSOR_TEST); scroll_bg_capture();
    }

    /* --- 泛光 + CRT 合成（关掉时整段跳过）--- */
    if(use_post){
    g_do_bloom = (frames % 3)==0;
#ifndef SKIPBLOOM
    if(g_crt_on && g_do_bloom){
    glDisable(GL_BLEND);
    glBindFramebuffer(GL_FRAMEBUFFER,glow_fbo[0]);
    glViewport(0,0,GW,GH);
    glUseProgram(prog_bright);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D,scene_tex);
    glUniform1i(bright_u_tex,0);
    fs_quad();

    glUseProgram(prog_blur);
    glUniform1i(blur_u_tex,0);
    glBindFramebuffer(GL_FRAMEBUFFER,glow_fbo[1]);
    glBindTexture(GL_TEXTURE_2D,glow_tex[0]);
    glUniform2f(blur_u_dir,1.0f/(float)GW,0.0f);
    fs_quad();
    glBindFramebuffer(GL_FRAMEBUFFER,glow_fbo[0]);
    glBindTexture(GL_TEXTURE_2D,glow_tex[1]);
    glUniform2f(blur_u_dir,0.0f,1.0f/(float)GH);
    fs_quad();
    }
#endif
    /* --- 合成（始终执行，保证整屏原子提交，避免闪烁）--- */
    glBindFramebuffer(GL_FRAMEBUFFER,0);
    glDisable(GL_BLEND);
    glViewport(0,0,PW,PH);
    glUseProgram(prog_post);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D,scene_tex);
#ifndef SKIPBLOOM
    glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D,glow_tex[0]);
#else
    glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D,0);
#endif
    glUniform1i(post_u_scene,0);
    glUniform1i(post_u_glow,1);
    glUniform1f(post_u_ca,g_ca);
    glUniform1f(post_u_crt, g_crt_on?1.0f:0.0f);
    glUniform1f(post_u_gamt, g_crt_on?(g_do_bloom?1.15f:0.0f):0.0f);
    fs_quad();
    glEnable(GL_BLEND);
    }

    long long _pn3=perf_ns();
    long long _t3=nowms();
    present();
    long long _t4=nowms();
    long long _pn4=perf_ns();
    perf_frame_finish((uint64_t)_pn4,(uint64_t)(_pn1-_pn0),(uint64_t)(_pn2-_pn1),
                      (uint64_t)(_pn3-_pn2),(uint64_t)(_pn4-_pn3),page);
    { static long long a1,a2,a3,a4; static int n=0; a1+=_t1-_t0; a2+=_t2-_t1; a3+=_t3-_t2; a4+=_t4-_t3;
      if(++n>=30){ FILE*fp=fopen(mp_runtime_file("frame.txt"),"w");
        if(fp){ fprintf(fp,"scene=%.1fms flush=%.1fms post=%.1fms present=%.1fms total=%.1fms\n",
          a1/30.0,a2/30.0,a3/30.0,a4/30.0,(a1+a2+a3+a4)/30.0); fclose(fp);}
        n=0;a1=a2=a3=a4=0; } }
    {
      static long long ft0=0; static int fn=0;
      fn++;
      if(now-ft0>=500){ g_fps=(float)fn*1000.0f/(float)(now-ft0); fn=0; ft0=now; }
    }

    /* ---- 帧率限制（省电降温）---- */
    {
      /* 有视频按视频节奏，有音乐 30fps，纯待机 12fps */
      int target;
      if(g_boost || g_touch_down || fabsf(scroll_vel)>0.015f || now<bench_scroll_until) target = 60;
      else                      target = 12;
      long long deadline=frame_begin_ns+1000000000LL/target;
      for(;;){
        long long remain=deadline-perf_ns();
        if(remain<=0) break;
        struct pollfd fds[2]; int nfds=0;
        if(tfd>=0) fds[nfds++]=(struct pollfd){.fd=tfd,.events=POLLIN};
        if(ctl_fd>=0) fds[nfds++]=(struct pollfd){.fd=ctl_fd,.events=POLLIN};
        struct timespec to={.tv_sec=remain/1000000000LL,.tv_nsec=remain%1000000000LL};
        int rc=ppoll(fds,(nfds_t)nfds,&to,NULL);
        if(rc<0 && errno==EINTR) continue;
        break; /* Input wakes immediately even when idle animation is 12 Hz. */
      }
    }
    if(0){
      static long long tprev=0;
      long long tn=nowms();
      if(tprev) printf("fps %.1f\n",300000.0/(double)(tn-tprev));
      tprev=tn;
    }

    frames++;
    if(frames%60==0){
      fps=60.0f/((float)(nowms()-t_last+1)/1000.0f);
    }
  }

  return 0;
}
