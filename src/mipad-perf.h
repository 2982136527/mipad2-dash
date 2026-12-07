#ifndef MIPAD_PERF_H
#define MIPAD_PERF_H

/*
 * Lightweight, non-blocking frame/DRM event statistics for the MiPad dash.
 *
 * The header owns internal state in the translation unit that includes it.
 * It performs no GL/DRM calls and never waits for a GPU or page-flip event.
 * perf_frame_finish() may write a small report at most once per two seconds.
 * The caller must supply a private MIPAD_PERF_REPORT_PATH to enable output;
 * the report is diagnostic only and contains no input data.
 *
 * Page-flip association is deliberately single-in-flight: call
 * perf_note_input() when an input changes UI state, perf_note_submit() after
 * the corresponding drmModePageFlip succeeds, and perf_flip_event() from the
 * page-flip callback. The callback consumes only the submitted sample. An
 * input noted after submit stays pending for a later submit and cannot be
 * charged to the previous flip.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#ifndef MIPAD_PERF_SAMPLE_CAP
#define MIPAD_PERF_SAMPLE_CAP 120U
#endif

#ifndef MIPAD_PERF_WINDOW_NS
#define MIPAD_PERF_WINDOW_NS 2000000000ULL
#endif

#ifndef MIPAD_PERF_REPORT_PATH
#define MIPAD_PERF_REPORT_PATH ""
#endif

typedef struct {
  uint64_t at_ns;
  uint64_t wall_ns;
  uint64_t cpu_ns;
  int page;
} mipad_perf_frame_sample_t;

typedef struct {
  uint64_t at_ns;
  uint64_t interval_ns;
  uint64_t queue_ns;
  uint32_t sequence_gap;
} mipad_perf_flip_sample_t;

typedef struct {
  uint64_t at_ns;
  uint64_t latency_ns;
} mipad_perf_input_sample_t;

typedef struct {
  uint64_t frame_start_ns;
  uint64_t previous_frame_start_ns;
  uint64_t last_finish_ns;
  int have_frame_start;
  int have_previous_frame_start;
  int have_last_finish;

  mipad_perf_frame_sample_t frames[MIPAD_PERF_SAMPLE_CAP];
  size_t frame_head;
  size_t frame_count;

  uint64_t last_flip_ns;
  uint64_t last_flip_submit_ns;
  unsigned last_flip_sequence;
  int have_last_flip;
  int have_last_submit;
  mipad_perf_flip_sample_t flips[MIPAD_PERF_SAMPLE_CAP];
  size_t flip_head;
  size_t flip_count;

  uint64_t pending_input_ns;
  int have_pending_input;
  uint64_t submitted_input_ns;
  int have_submitted_input;
  mipad_perf_input_sample_t inputs[MIPAD_PERF_SAMPLE_CAP];
  size_t input_head;
  size_t input_count;

  uint64_t last_report_ns;
} mipad_perf_state_t;

static mipad_perf_state_t mipad_perf_state;

/* Monotonic nanoseconds. A zero return means the platform clock failed. */
static inline uint64_t perf_clock_ns(void){
  struct timespec ts;
#if defined(CLOCK_MONOTONIC)
  if(clock_gettime(CLOCK_MONOTONIC,&ts)!=0) return 0;
#else
  return 0;
#endif
  if(ts.tv_sec<0 || ts.tv_nsec<0) return 0;
  return (uint64_t)ts.tv_sec*1000000000ULL+(uint64_t)ts.tv_nsec;
}

static int mipad_perf_u64_cmp(const void*a,const void*b){
  const uint64_t x=*(const uint64_t*)a, y=*(const uint64_t*)b;
  return x<y ? -1 : (x>y ? 1 : 0);
}

/* Nearest-rank percentile: p=50/95/99, result is one of the samples. */
static uint64_t mipad_perf_percentile(uint64_t*a,size_t n,unsigned p){
  size_t rank;
  if(!n) return 0;
  qsort(a,n,sizeof *a,mipad_perf_u64_cmp);
  rank=((size_t)p*n+99U)/100U;
  if(rank==0) rank=1;
  if(rank>n) rank=n;
  return a[rank-1];
}

static void mipad_perf_ring_frame(uint64_t at_ns,uint64_t wall_ns,
                                  uint64_t cpu_ns,int page){
  mipad_perf_state_t*s=&mipad_perf_state;
  mipad_perf_frame_sample_t*x=&s->frames[s->frame_head];
  x->at_ns=at_ns; x->wall_ns=wall_ns; x->cpu_ns=cpu_ns; x->page=page;
  s->frame_head=(s->frame_head+1U)%MIPAD_PERF_SAMPLE_CAP;
  if(s->frame_count<MIPAD_PERF_SAMPLE_CAP) s->frame_count++;
}

static void mipad_perf_ring_flip(uint64_t at_ns,uint64_t interval_ns,
                                 uint64_t queue_ns,uint32_t sequence_gap){
  mipad_perf_state_t*s=&mipad_perf_state;
  mipad_perf_flip_sample_t*x=&s->flips[s->flip_head];
  x->at_ns=at_ns; x->interval_ns=interval_ns; x->queue_ns=queue_ns;
  x->sequence_gap=sequence_gap;
  s->flip_head=(s->flip_head+1U)%MIPAD_PERF_SAMPLE_CAP;
  if(s->flip_count<MIPAD_PERF_SAMPLE_CAP) s->flip_count++;
}

static void mipad_perf_ring_input(uint64_t at_ns,uint64_t latency_ns){
  mipad_perf_state_t*s=&mipad_perf_state;
  mipad_perf_input_sample_t*x=&s->inputs[s->input_head];
  x->at_ns=at_ns; x->latency_ns=latency_ns;
  s->input_head=(s->input_head+1U)%MIPAD_PERF_SAMPLE_CAP;
  if(s->input_count<MIPAD_PERF_SAMPLE_CAP) s->input_count++;
}

/*
 * Start a frame at ns (normally perf_clock_ns()). Calling this once per loop
 * gives wall frame delta as the distance between consecutive frame starts.
 */
static inline void perf_frame_start(uint64_t ns){
  mipad_perf_state_t*s=&mipad_perf_state;
  if(!ns) ns=perf_clock_ns();
  if(!ns) return;
  if(s->have_frame_start){
    s->previous_frame_start_ns=s->frame_start_ns;
    s->have_previous_frame_start=1;
  }
  s->frame_start_ns=ns;
  s->have_frame_start=1;
}

/* Mark the input that changed UI state; it is consumed by the next submit. */
static inline void perf_note_input(uint64_t ns){
  mipad_perf_state_t*s=&mipad_perf_state;
  if(!ns) ns=perf_clock_ns();
  if(!ns) return;
  /* Coalesced input uses the earliest event, so its wait is not hidden. */
  if(!s->have_pending_input || ns<s->pending_input_ns){
    s->pending_input_ns=ns;
    s->have_pending_input=1;
  }
}

/*
 * Associate the pending input with the frame just accepted by page flip.
 * Call this only after drmModePageFlip returns success. A future timestamp is
 * retained instead of being attached to an earlier frame.
 */
static inline void perf_note_submit(uint64_t ns){
  mipad_perf_state_t*s=&mipad_perf_state;
  if(!ns) ns=perf_clock_ns();
  if(!ns) return;
  s->last_flip_submit_ns=ns;
  s->have_last_submit=1;
  if(!s->have_pending_input || s->pending_input_ns>ns) return;
  s->submitted_input_ns=s->pending_input_ns;
  s->have_submitted_input=1;
  s->have_pending_input=0;
}

/*
 * Consume one DRM page-flip event. libdrm passes sequence, tv_sec, tv_usec
 * after fd. DRM vblank timestamps are monotonic on the target kernel; event
 * deltas remain valid even if a caller uses a different epoch.
 */
static inline void perf_flip_event(unsigned sequence,unsigned tv_sec,unsigned tv_usec){
  mipad_perf_state_t*s=&mipad_perf_state;
  uint64_t event_ns=(uint64_t)tv_sec*1000000000ULL+
                    (uint64_t)tv_usec*1000ULL;
  uint64_t interval=0;
  uint32_t gap_count=1;
  uint64_t queue_ns=0;
  if(!event_ns) event_ns=perf_clock_ns();
  if(!event_ns) return;

  if(s->have_last_flip){
    if(event_ns>=s->last_flip_ns) interval=event_ns-s->last_flip_ns;
    {
      unsigned gap=sequence-s->last_flip_sequence;
      /* Ignore a reset/invalid jump; normal wrap-around remains valid. */
      if(gap>0U && gap<1000000U) gap_count=gap;
    }
    if(s->have_last_submit && event_ns>=s->last_flip_submit_ns){
      queue_ns=event_ns-s->last_flip_submit_ns;
      s->have_last_submit=0;
    }
    if(interval) mipad_perf_ring_flip(event_ns,interval,queue_ns,gap_count);
  }
  if(!s->have_last_flip && s->have_last_submit && event_ns>=s->last_flip_submit_ns){
    queue_ns=event_ns-s->last_flip_submit_ns;
    mipad_perf_ring_flip(event_ns,0,queue_ns,1U);
    s->have_last_submit=0;
  }
  s->last_flip_ns=event_ns;
  s->last_flip_sequence=sequence;
  s->have_last_flip=1;

  /* Only the frame explicitly marked by perf_note_submit may be charged. */
  if(s->have_submitted_input){
    if(event_ns>=s->submitted_input_ns &&
       event_ns-s->submitted_input_ns<=MIPAD_PERF_WINDOW_NS*2U){
      mipad_perf_ring_input(event_ns,event_ns-s->submitted_input_ns);
    }
    s->have_submitted_input=0;
  }
}

static size_t mipad_perf_collect_frames(uint64_t now,uint64_t*wall,
                                        uint64_t*cpu,uint64_t*first,
                                        uint64_t*last,int*page){
  mipad_perf_state_t*s=&mipad_perf_state;
  size_t n=0; *first=0; *last=0; *page=-1;
  for(size_t i=0;i<s->frame_count;i++){
    size_t idx=(s->frame_head+MIPAD_PERF_SAMPLE_CAP-i-1U)%MIPAD_PERF_SAMPLE_CAP;
    const mipad_perf_frame_sample_t*x=&s->frames[idx];
    if(now>x->at_ns && now-x->at_ns>MIPAD_PERF_WINDOW_NS) break;
    if(n<MIPAD_PERF_SAMPLE_CAP){
      wall[n]=x->wall_ns;
      cpu[n]=x->cpu_ns;
      if(!*last || x->at_ns<*first) *first=x->at_ns;
      if(x->at_ns>*last) *last=x->at_ns;
      *page=x->page;
      n++;
    }
  }
  return n;
}

static size_t mipad_perf_collect_flips(uint64_t now,uint64_t*interval,
                                       uint64_t*queue,uint64_t*gaps){
  mipad_perf_state_t*s=&mipad_perf_state;
  size_t n=0;
  *gaps=0;
  for(size_t i=0;i<s->flip_count;i++){
    size_t idx=(s->flip_head+MIPAD_PERF_SAMPLE_CAP-i-1U)%MIPAD_PERF_SAMPLE_CAP;
    const mipad_perf_flip_sample_t*x=&s->flips[idx];
    if(now>x->at_ns && now-x->at_ns>MIPAD_PERF_WINDOW_NS) break;
    if(n<MIPAD_PERF_SAMPLE_CAP){
      interval[n]=x->interval_ns;
      queue[n]=x->queue_ns;
      n++;
      *gaps+=x->sequence_gap;
    }
  }
  return n;
}

static size_t mipad_perf_collect_inputs(uint64_t now,uint64_t*latency){
  mipad_perf_state_t*s=&mipad_perf_state;
  size_t n=0;
  for(size_t i=0;i<s->input_count;i++){
    size_t idx=(s->input_head+MIPAD_PERF_SAMPLE_CAP-i-1U)%MIPAD_PERF_SAMPLE_CAP;
    const mipad_perf_input_sample_t*x=&s->inputs[idx];
    if(now>x->at_ns && now-x->at_ns>MIPAD_PERF_WINDOW_NS) break;
    if(n<MIPAD_PERF_SAMPLE_CAP) latency[n++]=x->latency_ns;
  }
  return n;
}

static double mipad_perf_ms(uint64_t ns){ return (double)ns/1000000.0; }

static void mipad_perf_report(uint64_t now_ns){
  uint64_t wall[MIPAD_PERF_SAMPLE_CAP],cpu[MIPAD_PERF_SAMPLE_CAP];
  uint64_t flips[MIPAD_PERF_SAMPLE_CAP],queue[MIPAD_PERF_SAMPLE_CAP];
  uint64_t latency[MIPAD_PERF_SAMPLE_CAP];
  uint64_t first=0,last=0,gaps=0;
  int page=-1;
  size_t frame_n=mipad_perf_collect_frames(now_ns,wall,cpu,&first,&last,&page);
  size_t wall_n=0;
  for(size_t i=0;i<frame_n;i++) if(wall[i]) wall[wall_n++]=wall[i];
  size_t flip_n=mipad_perf_collect_flips(now_ns,flips,queue,&gaps);
  size_t queue_n=0;
  for(size_t i=0;i<flip_n;i++) if(queue[i]) queue[queue_n++]=queue[i];
  size_t input_n=mipad_perf_collect_inputs(now_ns,latency);
  uint64_t wall_p50=mipad_perf_percentile(wall,wall_n,50);
  uint64_t wall_p95=mipad_perf_percentile(wall,wall_n,95);
  uint64_t wall_p99=mipad_perf_percentile(wall,wall_n,99);
  uint64_t wall_max=0;
  for(size_t i=0;i<wall_n;i++) if(wall[i]>wall_max) wall_max=wall[i];
  uint64_t cpu_p50=mipad_perf_percentile(cpu,frame_n,50);
  uint64_t cpu_p95=mipad_perf_percentile(cpu,frame_n,95);
  uint64_t cpu_max=0;
  for(size_t i=0;i<frame_n;i++) if(cpu[i]>cpu_max) cpu_max=cpu[i];
  uint64_t flip_p50=mipad_perf_percentile(flips,flip_n,50);
  uint64_t flip_p95=mipad_perf_percentile(flips,flip_n,95);
  uint64_t flip_p99=mipad_perf_percentile(flips,flip_n,99);
  uint64_t queue_p50=mipad_perf_percentile(queue,queue_n,50);
  uint64_t queue_p95=mipad_perf_percentile(queue,queue_n,95);
  uint64_t queue_p99=mipad_perf_percentile(queue,queue_n,99);
  uint64_t flip_max=0;
  for(size_t i=0;i<flip_n;i++) if(flips[i]>flip_max) flip_max=flips[i];
  uint64_t input_p50=mipad_perf_percentile(latency,input_n,50);
  uint64_t input_p95=mipad_perf_percentile(latency,input_n,95);
  uint64_t input_p99=mipad_perf_percentile(latency,input_n,99);
  double fps=(first && last>first && frame_n>1)?
             (double)(frame_n-1)*1000000000.0/(double)(last-first):0.0;

  FILE*f=fopen(MIPAD_PERF_REPORT_PATH,"w");
  if(!f) return;
  fprintf(f,"frames=%zu page=%d fps=%.3f window_ms=%.1f\n",
          frame_n,page,fps,first&&last>first?mipad_perf_ms(last-first):0.0);
  fprintf(f,"wall_ms p50=%.3f p95=%.3f p99=%.3f max=%.3f\n",
          mipad_perf_ms(wall_p50),mipad_perf_ms(wall_p95),
          mipad_perf_ms(wall_p99),mipad_perf_ms(wall_max));
  fprintf(f,"stages_ms p50=%.3f p95=%.3f max=%.3f\n",
          mipad_perf_ms(cpu_p50),mipad_perf_ms(cpu_p95),mipad_perf_ms(cpu_max));
  fprintf(f,"flip_interval_ms samples=%zu p50=%.3f p95=%.3f p99=%.3f max=%.3f sequence_gaps=%llu\n",
          flip_n,mipad_perf_ms(flip_p50),mipad_perf_ms(flip_p95),
          mipad_perf_ms(flip_p99),mipad_perf_ms(flip_max),
          (unsigned long long)gaps);
  fprintf(f,"submit_to_flip_ms samples=%zu p50=%.3f p95=%.3f p99=%.3f\n",
          queue_n,mipad_perf_ms(queue_p50),mipad_perf_ms(queue_p95),
          mipad_perf_ms(queue_p99));
  fprintf(f,"input_to_flip_ms samples=%zu p50=%.3f p95=%.3f p99=%.3f\n",
          input_n,mipad_perf_ms(input_p50),mipad_perf_ms(input_p95),
          mipad_perf_ms(input_p99));
  fclose(f);
}

/* Finish a frame and request a small report no more than once per 2 seconds. */
static inline void perf_frame_finish(uint64_t ns,uint64_t scene_ns,uint64_t flush_ns,
                              uint64_t post_ns,uint64_t present_ns,int page){
  mipad_perf_state_t*s=&mipad_perf_state;
  if(!ns) ns=perf_clock_ns();
  if(!ns) return;
  uint64_t wall=0;
  if(s->have_frame_start && s->have_previous_frame_start &&
     s->frame_start_ns>=s->previous_frame_start_ns){
    wall=s->frame_start_ns-s->previous_frame_start_ns;
  } else if(s->have_last_finish && ns>=s->last_finish_ns){
    wall=ns-s->last_finish_ns;
  }
  uint64_t cpu=scene_ns+flush_ns+post_ns+present_ns;
  mipad_perf_ring_frame(ns,wall,cpu,page);
  s->last_finish_ns=ns;
  s->have_last_finish=1;
  if(!s->last_report_ns || ns-s->last_report_ns>=MIPAD_PERF_WINDOW_NS){
    s->last_report_ns=ns;
    mipad_perf_report(ns);
  }
}

#endif /* MIPAD_PERF_H */
