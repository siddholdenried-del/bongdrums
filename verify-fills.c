/* SPDX-License-Identifier: GPL-3.0-only */
#include "sequence.h"
#include <assert.h>
#include <stdio.h>
static int bar(Sequencer *s,int *n) {
  int count=0;
  for(int i=0;i<88200;i++) {
    uint16_t h,a;
    assert(seq_span(s,1,&h,&a)==1);
    if(h) { assert(i>=66150); if(!count)*n=i; ++count; }
  }
  return count;
}
int main(void) {
  Sequencer s; int n=-1;
  seq_init(&s); seq_clear(&s);seq_set_tempo(&s,120);seq_fill_intensity(&s,100);seq_start(&s);
  for(int i=0;i<3;i++)assert(bar(&s,&n)==0);
  seq_select(&s,1);assert(bar(&s,&n)==4 && n==66150 && s.bank==1);
  for(int i=0;i<3;i++)assert(bar(&s,&n)==0);
  seq_fill_intensity(&s,1);seq_manual_fill(&s,1);assert(bar(&s,&n)==4);
  seq_manual_fill(&s,0);assert(bar(&s,&n)==0);
  seq_stop(&s);seq_start(&s);assert(bar(&s,&n)==0);
  for(int i=0;i<2;i++)assert(bar(&s,&n)==0);
  assert(bar(&s,&n)==1);
  seq_fill_intensity(&s,0);for(int i=0;i<4;i++)assert(bar(&s,&n)==0);
  seq_bank_cell(&s,1,2,12,1);seq_fill_intensity(&s,100);
  seq_stop(&s);seq_start(&s);
  for(int i=0;i<3;i++)assert(bar(&s,&n)==1);
  assert(bar(&s,&n)==4);
  assert(s.hits_b[1]==(1u<<12) && s.hits_b[3]==0);
  puts("PASS: transport phase, bank switch, restart, manual override, zero, original-hit collision");
}
