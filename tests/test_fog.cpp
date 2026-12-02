#include "game/fog.h"
#include <cstdio>
using namespace iw2::game;
int main(){ FogState f; int bad=0; if(f.consts(0).active) ++bad; f.command(500,4000,0.5f,0.25f,1,0,1000); auto c=f.consts(1000); if(!c.active||std::abs(c.scale+1.0f/3500)>1e-9f||std::abs(c.shift-4000.0f/3500)>1e-6f||std::abs(c.color[0]-128/255.0f)>1e-6f) ++bad; f.command(0,2000,0,0,0,1000,2000); auto m=f.current(2500); if(std::abs(m.farDist-3000)>1e-3f) ++bad; if(f.current(3000).farDist!=2000) ++bad; f.commandExp(0.001f,0,0,0,0,5000); auto e=f.consts(5000); if(!e.active||!e.exponential||std::abs(e.exponent+0.001f)>1e-9f) ++bad; if(!fogColorIsBlack(0x20)||fogColorIsBlack(0x10)||fogColorIsBlack(0x50)||!fogColorIsBlack(0x10,2)||fogColorIsBlack(0x20,1)) ++bad; 
    // The server's configstring 12 (World::fogConfig): the setexpfog / setcullfog command text of the script builtins.
    { FogState c; FogConfigTracker t; // a network client that never ran the level script
      if(t.update("",c,100)||c.consts(100).active) ++bad;                                         // no fog announced: nothing happens
      if(!t.update("0 1 0.0001 0.55 0.6 0.55 0",c,100)) ++bad;
      auto k=c.consts(100); if(!k.active||!k.exponential||std::abs(k.exponent+0.0001f)>1e-9f||std::abs(k.color[1]-0.6f)>1e-3f) ++bad;
      if(t.update("0 1 0.0001 0.55 0.6 0.55 0",c,200)) ++bad;                                    // the same string again: not applied twice
      if(!t.update("500 4000 1 0.5 0.25 1 1000",c,1000)||std::abs(c.current(1500).farDist-4000)>1e-3f) ++bad; // a linear fog replaces it
      if(c.consts(1000).exponential) ++bad;
      c.clear(); t.reset(); if(!t.update("0 1 0.0001 0.55 0.6 0.55 0",c,0)||!c.consts(0).active) ++bad; // a new level takes the same text again
      if(t.update("garbage",c,0)||!c.consts(0).active) ++bad;                                     // unreadable: the fog stays
      FogState d; if(!fogCommandApply(d,"0 1 0.00015 0.9 0.95 1 0",5)||d.consts(5).exponential==false) ++bad;
      if(fogSummary(FogConsts{})!="off"||fogSummary(d.consts(5)).rfind("exponential density",0)!=0) ++bad; }
    if(bad) std::printf("FAIL %d\n",bad); return bad; }
