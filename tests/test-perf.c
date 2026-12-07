#ifdef __APPLE__
#define _DARWIN_C_SOURCE 1
#endif
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>
static char test_perf_path[256];
#define MIPAD_PERF_REPORT_PATH test_perf_path
#include "../src/mipad-perf.h"
#include <assert.h>
int main(void){
#ifdef __APPLE__
  char directory[]="/private/tmp/mipad-perf-test.XXXXXX";
#else
  char directory[]="/tmp/mipad-perf-test.XXXXXX";
#endif
  umask(0077);
  assert(mkdtemp(directory));
  assert(snprintf(test_perf_path,sizeof test_perf_path,"%s/perf.txt",directory)>0);
  perf_frame_start(1000000000ULL);
  perf_frame_finish(1010000000ULL,1000000,200000,300000,400000,0);
  perf_frame_start(1020000000ULL);
  perf_frame_finish(1030000000ULL,1000000,200000,300000,400000,0);
  perf_note_input(1031000000ULL);
  perf_note_submit(1032000000ULL);
  perf_flip_event(100,1,100000);
  perf_note_submit(1033000000ULL);
  perf_flip_event(101,1,116666);
  perf_flip_event(103,1,149999);
  FILE*f=fopen(test_perf_path,"r"); assert(f); fclose(f);
  struct stat report;
  assert(stat(test_perf_path,&report)==0 && (report.st_mode&0777)==0600);
  assert(mipad_perf_state.flip_count==3);
  size_t last=(mipad_perf_state.flip_head+MIPAD_PERF_SAMPLE_CAP-1U)%MIPAD_PERF_SAMPLE_CAP;
  size_t prev=(last+MIPAD_PERF_SAMPLE_CAP-1U)%MIPAD_PERF_SAMPLE_CAP;
  assert(mipad_perf_state.flips[last].sequence_gap==2);
  assert(mipad_perf_state.flips[prev].queue_ns>0);
  assert(mipad_perf_state.input_count==1);
  assert(unlink(test_perf_path)==0);
  assert(rmdir(directory)==0);
  puts("perf tests passed");
  return 0;
}
