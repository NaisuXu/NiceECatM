// Copyright (C) 2026 Naisu Xu
// SPDX-License-Identifier: GPL-3.0-only

#include "app/cli.hpp"
#include "ui/workbench.hpp"
#include "platform/update_check.hpp"
#include "build_version.hpp"
#include <SDL3/SDL.h>
#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlrenderer3.h"
#include <iostream>
#include <string>
#include <cstdlib>
#include <cstring>
const char* niceecatmFontData();
const char* niceecatmMonoFontData();
int runDesktop(int argc,char**argv) {
    int frames=0,device=0,width=1366,height=768;bool smoke=false,smokeCyclic=false;std::string screenshot,language,tab,smokeUpdate,esiImage;
    for(int i=1;i<argc;++i){std::string a=argv[i];if(a=="--ui-smoke")smoke=true;
      else if(a=="--ui-smoke-cyclic"){smoke=true;smokeCyclic=true;}
      else if(a=="--ui-smoke-update"&&i+1<argc){
        smoke=true;smokeUpdate=argv[++i];
        if(smokeUpdate!="available"&&smokeUpdate!="unavailable"&&smokeUpdate!="current")return 2;
      }
      else if(a=="--frames"&&i+1<argc)frames=std::max(1,std::atoi(argv[++i]));
      else if(a=="--screenshot"&&i+1<argc)screenshot=argv[++i];
      else if(a=="--language"&&i+1<argc){language=argv[++i];if(language!="en"&&language!="zh-CN")return 2;}
      else if(a=="--tab"&&i+1<argc)tab=argv[++i];
      else if(a=="--esi-image"&&i+1<argc)esiImage=argv[++i];
      else if(a=="--device"&&i+1<argc)device=std::max(0,std::atoi(argv[++i]));
      else if(a=="--width"&&i+1<argc)width=std::max(1100,std::atoi(argv[++i]));
      else if(a=="--height"&&i+1<argc)height=std::max(720,std::atoi(argv[++i]));
      else {std::cerr<<"Unknown GUI argument: "<<a<<'\n';return 2;}}
    if(smokeCyclic){frames=std::max(60,frames);if(tab.empty())tab="diagnostics";}
    if(!esiImage.empty()&&tab.empty())tab="eeprom";
    if(smokeCyclic&&tab=="eeprom"){std::cerr<<"Cyclic UI smoke cannot run in Programming mode.\n";return 2;}
    const auto startupMode=tab=="eeprom"?niceecatm::ConnectionMode::Programming:
        smoke?niceecatm::ConnectionMode::Simulation:niceecatm::ConnectionMode::Hardware;
    if(!SDL_Init(SDL_INIT_VIDEO)){std::cerr<<SDL_GetError()<<'\n';return 1;}
    auto* window=SDL_CreateWindow("NiceECatM · EtherCAT Workbench",width,height,SDL_WINDOW_RESIZABLE|SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if(!window){SDL_Quit();return 1;}
    SDL_SetWindowMinimumSize(window,1100,720);
    auto* renderer=SDL_CreateRenderer(window,nullptr);
    if(!renderer)renderer=SDL_CreateRenderer(window,"software");
    if(!renderer){SDL_DestroyWindow(window);SDL_Quit();return 1;}
    SDL_SetRenderVSync(renderer,1);
    IMGUI_CHECKVERSION();ImGui::CreateContext();
    auto&io=ImGui::GetIO();io.IniFilename=nullptr;io.ConfigFlags|=ImGuiConfigFlags_NavEnableKeyboard;
    ImFontConfig fontCfg;fontCfg.OversampleH=2;fontCfg.OversampleV=1;
    auto* regular=io.Fonts->AddFontFromMemoryCompressedBase85TTF(niceecatmFontData(),14.0f,&fontCfg);
    auto* small=io.Fonts->AddFontFromMemoryCompressedBase85TTF(niceecatmFontData(),12.0f,&fontCfg);
    auto* title=io.Fonts->AddFontFromMemoryCompressedBase85TTF(niceecatmFontData(),20.0f,&fontCfg);
    auto* value=io.Fonts->AddFontFromMemoryCompressedBase85TTF(niceecatmFontData(),28.0f,&fontCfg);
    ImFontConfig monoCfg;monoCfg.SizePixels=14;monoCfg.OversampleH=2;monoCfg.OversampleV=1;
    auto* mono=io.Fonts->AddFontFromMemoryCompressedBase85TTF(niceecatmMonoFontData(),14.0f,&monoCfg);
    ImFontConfig fallbackCfg=fontCfg;fallbackCfg.MergeMode=true;
    io.Fonts->AddFontFromMemoryCompressedBase85TTF(niceecatmFontData(),13.0f,&fallbackCfg);
    niceecatm::configureWorkbenchFonts(regular,small,title,value,mono);
    ImGui_ImplSDL3_InitForSDLRenderer(window,renderer);ImGui_ImplSDLRenderer3_Init(renderer);
    // Scan on Diagnostics and visit a data page for the first time in OP.
    const bool openTabAfterOp=smokeCyclic&&(tab=="sdo"||tab=="pdo");
    const char* startupTab=openTabAfterOp?"diagnostics":tab.c_str();
    niceecatm::configureWorkbench(language.empty()?nullptr:language.c_str(),startupTab,device);
    niceecatm::configureWorkbenchEepromImage(esiImage.empty()?nullptr:esiImage.c_str());
    niceecatm::configureWorkbenchMode(startupMode);
    niceecatm::updates::Checker updateChecker;
    niceecatm::configureWorkbenchUpdates(&updateChecker);
    // No network requests in CLI/smoke runs, and no master commands in this worker.
    if(!smoke)updateChecker.start(NICEECATM_VERSION);
    else if(!smokeUpdate.empty())updateChecker.start(NICEECATM_VERSION,[smokeUpdate](const std::atomic<bool>&) {
      if(smokeUpdate=="unavailable")return niceecatm::updates::Response{0,{},"Offline smoke fixture"};
      const std::string version=smokeUpdate=="available"?"209901010000":NICEECATM_VERSION;
      return niceecatm::updates::Response{200,"{\"tag_name\":\""+version+"\",\"draft\":false,\"prerelease\":false}",{}};
    });
    niceecatm::Controller controller;
    if(startupMode==niceecatm::ConnectionMode::Programming){
      // An EEPROM startup/smoke fixture selects Programming without opening
      // an interface or sending frames to physical slaves.
      niceecatm::Command c;c.kind=niceecatm::CommandKind::SetMode;c.connection.mode=startupMode;controller.submit(c);
    }
    else if(smoke){niceecatm::Command c;c.kind=niceecatm::CommandKind::Scan;c.connection.mode=startupMode;c.connection.primary="sim0";controller.submit(c);}
    else {niceecatm::Command c;c.kind=niceecatm::CommandKind::RefreshAdapters;c.connection.mode=niceecatm::ConnectionMode::Hardware;controller.submit(c);}
    bool done=false,cyclicRequested=false;int frame=0,exitCode=0,cyclicSamples=0;uint64_t lastCyclicSample=0;
    while(!done){SDL_Event event;while(SDL_PollEvent(&event)){
      ImGui_ImplSDL3_ProcessEvent(&event);
      if(event.type==SDL_EVENT_QUIT||(event.type==SDL_EVENT_WINDOW_CLOSE_REQUESTED&&event.window.windowID==SDL_GetWindowID(window)))done=true;
    }
      if(smokeCyclic) {
        const auto snapshot=controller.snapshot();
        if(!cyclicRequested&&snapshot.simulation&&snapshot.mapped&&!snapshot.busy) {
          if(openTabAfterOp&&device==4) {
            const auto& slaves=snapshot.slaves;
            if(slaves.size()<4||!slaves[3].sdoDictionary||!slaves[3].sdoDictionary->complete||
               slaves[3].sdoDictionary->objects.size()!=4) {
              std::cerr<<"The completed scan did not prepare the SDO dictionary before first opening a data page.\n";
              exitCode=1;
            }
          }
          niceecatm::Command command;command.kind=niceecatm::CommandKind::State;command.state=niceecatm::AlState::Op;
          cyclicRequested=controller.submit(command)!=0;
        }
        if(snapshot.running&&snapshot.actualCycleUs>0&&snapshot.cycles!=lastCyclicSample) {
          if(openTabAfterOp&&cyclicSamples==0)niceecatm::configureWorkbench(nullptr,tab.c_str());
          lastCyclicSample=snapshot.cycles;++cyclicSamples;
        }
      }
      ImGui_ImplSDLRenderer3_NewFrame();ImGui_ImplSDL3_NewFrame();ImGui::NewFrame();niceecatm::drawWorkbench(controller);
      // TextEditor is a third-party ImGui widget and sets WantTextInput
      // during rendering.  SDL3's backend updates IME state before the frame,
      // so explicitly mirror the request here for the next frame; otherwise
      // key presses such as Backspace work while printable text events never
      // reach the editor.
      if(io.WantTextInput) {
        if(!SDL_TextInputActive(window))SDL_StartTextInput(window);
      } else if(SDL_TextInputActive(window))SDL_StopTextInput(window);
      ImGui::Render();
      SDL_SetRenderScale(renderer,io.DisplayFramebufferScale.x,io.DisplayFramebufferScale.y);
      SDL_SetRenderDrawColor(renderer,242,246,249,255);SDL_RenderClear(renderer);
      ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(),renderer);
      ++frame;
      if(frames>0&&frame>=frames&&(!smokeCyclic||cyclicSamples>=3||frame>=frames+300)){
        if(!smokeUpdate.empty()) {
          const auto expected=smokeUpdate=="available"?niceecatm::updates::State::Available:
            smokeUpdate=="current"?niceecatm::updates::State::Current:niceecatm::updates::State::Unavailable;
          if(updateChecker.snapshot().state!=expected){std::cerr<<"Update UI fixture did not finish.\n";exitCode=1;}
          for(const auto* child:ImGui::GetCurrentContext()->Windows) {
            const char* leaf=std::strrchr(child->Name,'/');leaf=leaf?leaf+1:child->Name;
            if(child->Active&&std::strncmp(leaf,"top_",4)==0&&(child->ScrollMax.x>0.5f||child->ScrollMax.y>0.5f)) {
              std::cerr<<"Update header layout overflow.\n";exitCode=1;
            }
            if(child->Active&&(child->Flags&ImGuiWindowFlags_Popup)) {
              std::cerr<<"Update check unexpectedly opened a popup.\n";exitCode=1;
            }
          }
        }
        if(smoke&&tab=="eeprom") {
          int checked=0;
          for(const auto* child:ImGui::GetCurrentContext()->Windows) {
            const char* leaf=std::strrchr(child->Name,'/');leaf=leaf?leaf+1:child->Name;
            if(!child->Active)continue;
            if(std::strncmp(leaf,"page-tabs_",10)==0&&child->ScrollMax.y>0.5f){std::cerr<<"EEPROM tab strip has vertical overflow.\n";exitCode=1;}
            const bool card=std::strncmp(leaf,"eeprom-image_",13)==0||std::strncmp(leaf,"eeprom-target_",14)==0;
            const bool body=std::strncmp(leaf,"eeprom-image-scroll_",20)==0||std::strncmp(leaf,"eeprom-target-scroll_",21)==0;
            if(!card&&!body)continue;
            ++checked;
            if(child->ScrollMax.x>0.5f||(card&&child->ScrollMax.y>0.5f)) {
              std::cerr<<"EEPROM layout overflow: "<<child->Name<<" ("<<child->ScrollMax.x<<", "<<child->ScrollMax.y<<")\n";exitCode=1;
            }
          }
          if(checked!=4){std::cerr<<"EEPROM layout check did not find both cards and scrolling bodies.\n";exitCode=1;}
          const auto snapshot=controller.snapshot();
          if(snapshot.connection.mode!=niceecatm::ConnectionMode::Programming||snapshot.connected||snapshot.mapped||snapshot.running){
            std::cerr<<"EEPROM UI smoke did not remain in offline Programming mode.\n";exitCode=1;
          }
        }
        if(smoke&&tab=="foe") {
          int checked=0;
          for(const auto* child:ImGui::GetCurrentContext()->Windows) {
            const char* leaf=std::strrchr(child->Name,'/');leaf=leaf?leaf+1:child->Name;
            if(!child->Active)continue;
            const bool card=std::strncmp(leaf,"foe-file_",9)==0||std::strncmp(leaf,"foe-transfer_",13)==0;
            const bool body=std::strncmp(leaf,"foe-file-body_",14)==0||std::strncmp(leaf,"foe-transfer-body_",18)==0;
            if(!card&&!body)continue;
            ++checked;
            if(child->ScrollMax.x>0.5f||child->ScrollMax.y>0.5f) {
              std::cerr<<"FoE default layout overflow: "<<child->Name<<" ("<<child->ScrollMax.x<<", "<<child->ScrollMax.y<<")\n";exitCode=1;
            }
          }
          if(checked!=4){std::cerr<<"FoE layout check did not find both cards and bodies.\n";exitCode=1;}
        }
        if(smoke&&tab=="sdo"&&device==4) {
          const auto snapshot=controller.snapshot();
          if(snapshot.slaves.size()<4||!snapshot.slaves[3].sdoDictionary||!snapshot.slaves[3].sdoDictionary->complete||snapshot.slaves[3].sdoDictionary->objects.size()!=4) {
            std::cerr<<"SDO UI smoke did not discover the simulation dictionary.\n";exitCode=1;
          }
          int checked=0;
          for(const auto* child:ImGui::GetCurrentContext()->Windows) {
            const char* leaf=std::strrchr(child->Name,'/');leaf=leaf?leaf+1:child->Name;
            if(!child->Active||(std::strncmp(leaf,"sdo-page_",9)&&std::strncmp(leaf,"sdo-object-dictionary_",22)))continue;
            ++checked;
            if(child->ScrollMax.x>0.5f||child->ScrollMax.y>0.5f) {
              std::cerr<<"SDO dictionary layout overflow: "<<child->Name<<" ("<<child->ScrollMax.x<<", "<<child->ScrollMax.y<<")\n";exitCode=1;
            }
          }
          if(checked!=2){std::cerr<<"SDO dictionary layout check did not find both windows.\n";exitCode=1;}
        }
        if(smokeCyclic) {
          const auto snapshot=controller.snapshot();
          if(!snapshot.simulation||!snapshot.running||cyclicSamples<3) {
            std::cerr<<"Cyclic UI smoke did not produce populated simulation history.\n";exitCode=1;
          }
          if(openTabAfterOp&&device==4) {
            const char* tableName=tab=="pdo"?"/signal-table_":"/sdo-dictionary-table_";
            auto& context=*ImGui::GetCurrentContext();
            bool hasRows=false;
            for(int n=0;n<context.Tables.GetMapSize();++n) {
              const auto* table=context.Tables.TryGetMapData(n);
              if(table&&table->LastFrameActive==context.FrameCount&&std::strstr(table->InnerWindow->Name,tableName))
                hasRows=table->CurrentRow>=3; // EL3062 has three PDO signals and more than three SDO entries.
            }
            if(!hasRows){std::cerr<<"First visit to "<<tab<<" in OP did not display simulated entries.\n";exitCode=1;}
          }
          if(tab=="diagnostics") {
            int checked=0;
            for(const auto* child:ImGui::GetCurrentContext()->Windows) {
              const char* leaf=std::strrchr(child->Name,'/');leaf=leaf?leaf+1:child->Name;
              if(!child->Active||(std::strncmp(leaf,"diagnostics-history_",20)&&std::strncmp(leaf,"diagnostics-page_",17)))continue;
              ++checked;
              if(child->ScrollMax.x>0.5f||child->ScrollMax.y>0.5f) {
                std::cerr<<"Cyclic diagnostics layout overflow: "<<child->Name<<" ("<<child->ScrollMax.x<<", "<<child->ScrollMax.y<<")\n";exitCode=1;
              }
            }
            if(checked!=2){std::cerr<<"Cyclic diagnostics layout check did not find both windows.\n";exitCode=1;}
          }
        }
        if(!screenshot.empty()){auto*surface=SDL_RenderReadPixels(renderer,nullptr);if(!surface||!SDL_SaveBMP(surface,screenshot.c_str())){std::cerr<<SDL_GetError()<<'\n';if(surface)SDL_DestroySurface(surface);niceecatm::shutdownScripts();return 1;}SDL_DestroySurface(surface);}
        done=true;
      }
      SDL_RenderPresent(renderer);SDL_Delay(5);
    }
    niceecatm::shutdownScripts();
    niceecatm::configureWorkbenchUpdates(nullptr);
    SDL_StopTextInput(window);
    ImGui_ImplSDLRenderer3_Shutdown();ImGui_ImplSDL3_Shutdown();ImGui::DestroyContext();SDL_DestroyRenderer(renderer);SDL_DestroyWindow(window);SDL_Quit();
    updateChecker.stop();
    return exitCode;
}
