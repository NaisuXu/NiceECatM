// Copyright (C) 2026 Naisu Xu
// SPDX-License-Identifier: GPL-3.0-only

#include "master/controller.hpp"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <thread>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {
std::mutex gateMutex;
std::condition_variable gate;
bool entered=false,released=false;
std::atomic<bool> staleHealth{false};
std::atomic<uint64_t> observedCycles{0};
std::atomic<int> pendingDiagnostic{0};
std::atomic<bool> holdScan{false};
std::atomic<bool> holdSdoForStop{false};
int checks=0;
void check(bool value,const char* message) {++checks;if(!value)throw std::runtime_error(message);}
bool waitFor(const std::function<bool()>& condition) {
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
    while(std::chrono::steady_clock::now()<deadline) {if(condition())return true;std::this_thread::sleep_for(std::chrono::milliseconds(2));}
    return condition();
}
}

// The controller test substitutes only the hardware factory. No driver or network is touched.
namespace niceecatm {
class BlockingBackend final:public Backend {
    std::unique_ptr<Backend> simulation_=makeSimulation();
    unsigned scanNumber_=0;
public:
    Result adapters() override {return simulation_->adapters();}
    Result scan(const Connection& c,const ScanControl& control) override {
        auto result=simulation_->scan(c);
        if(!result.ok)return result;
        const auto total=int(simulation_->snapshot().slaves.size());
        for(int slave=1;slave<=total;++slave) {
            control.progress({slave-1,total,slave,ScanPhase::SdoDictionary});
            while(slave==2&&holdScan.load()) {
                if(control.canceled())return {false,"Scan cancelled.",{}};
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
        ++scanNumber_;
        return result;
    }
    Result state(int slave,AlState s) override {return simulation_->state(slave,s);}
    Result setCycle(int cycleUs) override {return simulation_->setCycle(cycleUs);}
    Result start() override {return simulation_->start();}
    Result stop() override {return simulation_->stop();}
    Result readRegister(int slave,uint16_t offset,int length) override {
        std::unique_lock<std::mutex> lock(gateMutex);entered=true;gate.notify_all();
        if(!gate.wait_for(lock,std::chrono::seconds(3),[]{return released;}))return {false,"Test gate timed out.",{}};
        return simulation_->readRegister(slave,offset,length);
    }
    Result writeRegister(int slave,uint16_t offset,const std::vector<uint8_t>& b) override {return simulation_->writeRegister(slave,offset,b);}
    Result readSdo(int slave,uint16_t index,uint8_t sub,int size,const SdoCycleBudget& budget) override {
        // Emulate a slave with a slow mailbox, yielding repeatedly at the
        // same boundary that the real transport uses between mailbox polls.
        if(budget) {
            const auto delay=holdSdoForStop.load()?std::chrono::seconds(3):std::chrono::milliseconds(150);
            const auto deadline=std::chrono::steady_clock::now()+delay;
            while(std::chrono::steady_clock::now()<deadline) {
                if(budget()<=0)return {false,"Test SDO interrupted.",{}};
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
        return simulation_->readSdo(slave,index,sub,size,budget);
    }
    Result writeSdo(int slave,uint16_t index,uint8_t sub,const std::vector<uint8_t>& b,const SdoCycleBudget& budget) override {return simulation_->writeSdo(slave,index,sub,b,budget);}
    Result readSdoDictionary(int slave,const SdoCycleBudget& budget) override {
        if(budget) {
            const auto deadline=std::chrono::steady_clock::now()+std::chrono::milliseconds(150);
            while(std::chrono::steady_clock::now()<deadline) {
                if(budget()<=0)return {false,"Test dictionary discovery interrupted.",{}};
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
        return simulation_->readSdoDictionary(slave,budget);
    }
    Result writeOutput(int slave,int offset,const std::vector<uint8_t>& b) override {return simulation_->writeOutput(slave,offset,b);}
    void cycle() override {simulation_->cycle();++observedCycles;}
    void close() override {simulation_->close();}
    Snapshot snapshot() const override {
        auto s=simulation_->snapshot();s.simulation=false;
        if(staleHealth.load())s.status="Working counter failed: inputs stale";
        if(holdScan.load()&&s.connected) {
            // Inventory may arrive before transport statistics have been
            // initialized for the new map. Poison only this intermediate view.
            s.cycles=75;s.missed=3;s.errors=2;s.actualCycleUs=1234;s.maxJitterUs=234;
        }
        if(s.connected) {
            auto& names=s.slaves.back().pdoEntries.back().names;
            names={{0,"Discovered on scan "+std::to_string(scanNumber_)}};
        }
        return s;
    }
    std::vector<Result> takeDiagnostics() override {
        const int notice=pendingDiagnostic.exchange(0);
        if(notice==1)return {{false,"AL test: status read failed",{}}};
        if(notice==2)return {{true,"AL test: status read recovered",{}}};
        return {};
    }
};
std::unique_ptr<Backend> makeSoem() {return std::make_unique<BlockingBackend>();}
}

int main() {
    using namespace niceecatm;
    try {
        Controller controller;
        check(waitFor([&]{return !controller.snapshot().adapters.empty();}),"Worker initializes without blocking GUI");
        auto initial=controller.snapshot();check(!initial.simulation&&!initial.connected&&initial.connection.mode==ConnectionMode::Hardware,"Default is unconnected Hardware");
        auto send=[&](Command command) {
            auto id=controller.submit(std::move(command));check(id!=0,"Command admitted");
            check(waitFor([&]{return controller.snapshot().completed==id&&!controller.snapshot().busy;}),"Command completes");
            return controller.snapshot();
        };
        Command scan;scan.kind=CommandKind::Scan;scan.connection.mode=ConnectionMode::Simulation;scan.connection.primary="sim-primary";
        auto view=send(scan);check(view.result.ok&&view.connected&&view.generation>initial.generation,"Scan creates a fresh generation");
        Command cycle;cycle.kind=CommandKind::SetCycle;cycle.connection.cycleUs=20000;
        view=send(cycle);check(view.result.ok&&view.connection.cycleUs==20000,"Connected PRE-OP accepts target cycle update");
        const auto oldGeneration=view.generation;
        view=send(scan);check(view.result.ok&&view.generation>oldGeneration,"Rescan invalidates prior generation");
        Command output;output.kind=CommandKind::WriteOutput;output.slave=5;output.offset=0;output.data={0xaa};output.generation=oldGeneration;
        view=send(output);check(!view.result.ok&&view.slaves[4].outputs[0]==0,"Old output command rejected after rescan");
        output.generation=0;view=send(output);check(view.result.ok&&view.slaves[4].outputs[0]==0xaa,"Current output command applied directly");
        Command dictionary;dictionary.kind=CommandKind::ReadSdoDictionary;dictionary.slave=4;
        const auto dictionaryGeneration=view.generation;
        view=send(dictionary);check(view.result.ok&&view.slaves[3].sdoDictionary&&view.slaves[3].sdoDictionary->complete,"PRE-OP dictionary command publishes immutable metadata");
        check(view.generation==dictionaryGeneration&&!view.running&&view.cycles==0,"Dictionary discovery does not reconnect, change state or start I/O");
        dictionary.generation=oldGeneration;view=send(dictionary);check(!view.result.ok,"Stale dictionary command is rejected");dictionary.generation=0;
        Command state;state.kind=CommandKind::State;state.state=AlState::Op;
        view=send(state);check(view.result.ok&&view.running,"OP starts cyclic owner");
        check(waitFor([&]{return controller.snapshot().cycles>2;}),"Cyclic process exchange advances independently of GUI");
        Command sdo;sdo.kind=CommandKind::WriteSdo;sdo.slave=4;sdo.index=0x8000;sdo.subindex=0x11;sdo.data={0x34,0x12};
        view=send(sdo);check(view.result.ok&&view.running,"Controller admits SDO writes during cyclic I/O");
        sdo.kind=CommandKind::ReadSdo;sdo.length=2;
        view=send(sdo);check(view.result.ok&&view.result.data==sdo.data&&view.slaves[3].state==8,"Controller reads back the value in OP");
        sdo.index=0xDEAD;view=send(sdo);
        check(!view.result.ok&&view.result.message.find("0x06020000")!=std::string::npos,"Controller preserves SDO aborts during cyclic I/O");
        const auto cyclesAtAbort=view.cycles;
        check(waitFor([&]{const auto next=controller.snapshot();return next.running&&next.wkc==next.expectedWkc&&next.cycles>cyclesAtAbort;}),
              "Cyclic exchange continues after an SDO abort in OP");
        view=send(dictionary);check(view.result.ok&&view.running&&view.slaves[3].sdoDictionary->complete,"Dictionary refresh succeeds while simulation stays in OP");
        state.state=AlState::PreOp;view=send(state);check(view.result.ok&&!view.running&&view.slaves[4].state==2,"Lower-state request stops cycles first");
        check(view.slaves[4].outputs[0]==0xaa,"State control preserves output image");

        Command disconnectBeforeMode;disconnectBeforeMode.kind=CommandKind::Disconnect;view=send(disconnectBeforeMode);
        Command hardware;hardware.kind=CommandKind::SetMode;hardware.connection.mode=ConnectionMode::Hardware;
        const auto beforeMode=view.generation;view=send(hardware);
        check(!view.connected&&view.slaves.empty()&&view.generation>beforeMode,"Mode changes clear prior devices and advance generation");
        auto discoveredName=[](const Snapshot& s){return pdoEntryName(s.slaves.back().pdoEntries.back(),false);};
        check(controller.setScriptRunning(true),"Script acquires bus for its scan");
        scan.connection.mode=ConnectionMode::Hardware;
        holdScan=true;
        const auto scanTicket=controller.submit(scan);
        check(scanTicket&&waitFor([&]{return controller.snapshot().scan.slave==2;}),"Worker publishes multi-slave scan progress");
        view=controller.snapshot();
        check(view.busy&&view.scan.request==scanTicket&&view.scan.completed==1&&view.scan.total==int(view.slaves.size())&&
              view.scan.phase==ScanPhase::SdoDictionary&&!view.mapped,"Topology and completed count are visible while map is unavailable");
        check(view.cycles==0&&view.missed==0&&view.actualCycleUs==0&&view.maxJitterUs==0&&view.errors==0&&view.wkc==0&&view.expectedWkc==0,
              "Scan progress cannot publish old cycle metrics or an unconfirmed working counter");
        check(controller.pending(scanTicket)&&!controller.submit(state)&&!controller.submit(output)&&!controller.submit(dictionary),
              "Preparing scan rejects state and output changes and mailbox requests");
        check(waitFor([&]{
            const auto snapshot=controller.snapshot();
            for(const auto& line:snapshot.logs)if(line.message=="Slave 2/5: Reading SDO dictionary")return true;
            return false;
        }),"A slow scan reports the active slave and phase in the shared log before it finishes");
        holdScan=false;
        Result prepared;
        check(waitFor([&]{return controller.result(scanTicket,prepared);})&&prepared.ok,"Script scan finishes after descriptions");
        view=controller.snapshot();
        check(view.scan.request==0&&!view.busy&&view.mapped&&discoveredName(view)=="Discovered on scan 1","Prepared names become available on completion");
        controller.setScriptRunning(false);
        holdScan=true;
        const auto cancelScan=controller.submit(scan);
        check(cancelScan&&waitFor([&]{return controller.snapshot().scan.slave==2;})&&controller.cancel(cancelScan),"Cancel scan during dictionary discovery");
        check(waitFor([&]{return controller.result(cancelScan,prepared);})&&!prepared.ok&&!controller.snapshot().connected&&
              controller.snapshot().slaves.empty(),"Cancelled rescan discards the partial inventory and connection");
        const auto dropScan=controller.submit(scan);
        check(dropScan&&waitFor([&]{return controller.snapshot().scan.slave==2;}),"Another scan may start after cancellation");
        const auto drop=controller.submit(disconnectBeforeMode);
        check(drop&&waitFor([&]{return controller.result(drop,prepared);})&&prepared.ok&&!controller.snapshot().connected&&
              controller.result(dropScan,prepared)&&!prepared.ok,"Disconnect cancels an active scan before disconnecting");
        holdScan=false;
        view=send(scan);check(view.result.ok&&discoveredName(view)=="Discovered on scan 2","Rescan publishes the new complete metadata");
        state.state=AlState::Op;view=send(state);check(view.result.ok&&view.running,"OP starts after preparation");
        const auto cyclesBeforeDiscovery=observedCycles.load();
        view=send(dictionary);
        check(view.result.ok&&view.running&&view.slaves[3].state==8&&view.slaves[3].sdoDictionary&&view.slaves[3].sdoDictionary->complete&&
              observedCycles.load()>=cyclesBeforeDiscovery+3,"Manual dictionary refresh after OP completes across live PDO cycles");
        sdo.index=0x1000;sdo.subindex=0;sdo.length=4;
        const auto cyclesBeforeRead=observedCycles.load();
        view=send(sdo);
        check(view.result.ok&&view.result.data.size()==4&&view.running&&observedCycles.load()>=cyclesBeforeRead+3,
              "Slow SDO upload completes with intervening PDO cycles");
        holdSdoForStop=true;
        const auto slowReadId=controller.submit(sdo);
        const auto cyclesBeforeStop=view.cycles;
        check(slowReadId&&waitFor([&]{
            const auto pending=controller.snapshot();
            return pending.busy&&pending.running&&pending.cycles>=cyclesBeforeStop+3&&controller.pending(slowReadId);
        }),"Pending SDO publishes busy status and current cyclic data together");
        state.state=AlState::PreOp;view=send(state);check(view.result.ok,"Return to stopped PRE-OP");
        Result interrupted;
        check(controller.result(slowReadId,interrupted)&&!interrupted.ok&&interrupted.message=="Test SDO interrupted."&&!view.running,
              "Priority PRE-OP interrupts an active SDO and preserves its completion result");
        holdSdoForStop=false;
        check(discoveredName(view)=="Discovered on scan 2","Back in PRE-OP the discovered description is retained");
        cycle.connection.cycleUs=100000;view=send(cycle);
        observedCycles=0;state.state=AlState::Op;view=send(state);
        check(waitFor([]{return observedCycles.load()>0;}),"Long-period exchange starts");
        const auto stopStart=std::chrono::steady_clock::now();
        state.state=AlState::PreOp;view=send(state);
        check(view.result.ok&&!view.running&&std::chrono::steady_clock::now()-stopStart<std::chrono::milliseconds(80),
              "Priority state command interrupts a 100 ms cycle wait");
#ifdef _WIN32
        // This backend does not call SOEM or timeBeginPeriod: the worker must
        // sustain short deadlines without depending on a driver's timer state.
        constexpr DWORD HighResolution=0x00000002;
        const HANDLE timer=CreateWaitableTimerExW(nullptr,nullptr,HighResolution,TIMER_MODIFY_STATE|SYNCHRONIZE);
        if(timer) {
            CloseHandle(timer);
            cycle.connection.cycleUs=500;view=send(cycle);
            observedCycles=0;state.state=AlState::Op;view=send(state);
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            state.state=AlState::PreOp;view=send(state);
            // A broad margin allows loaded CI machines, but catches the old
            // approximately 15.6 ms CV tick (only about 20 cycles in 300 ms).
            check(view.result.ok&&observedCycles.load()>100,"High-resolution wait avoids the default 15.6 ms timer tick");
        }
#endif
        state.state=AlState::Op;view=send(state);staleHealth=true;
        check(waitFor([&]{return controller.snapshot().status=="Working counter failed: inputs stale";}),"Live transport health is not hidden by the previous command result");
        pendingDiagnostic=1;
        check(waitFor([&]{
            for(const auto& entry:controller.snapshot().logs)
                if(entry.message=="AL test: status read failed")return entry.error;
            return false;
        }),"Asynchronous AL failures reach the global log during cyclic exchange");
        pendingDiagnostic=2;
        staleHealth=false;state.state=AlState::PreOp;view=send(state);
        unsigned failedNotices=0,recoveredNotices=0;
        for(const auto& entry:view.logs) {
            if(entry.message=="AL test: status read failed")++failedNotices;
            if(entry.message=="AL test: status read recovered"&&!entry.error)++recoveredNotices;
        }
        check(failedNotices==1&&recoveredNotices==1,"Global log keeps one failure and one recovery across command publication");
        Command read;read.kind=CommandKind::ReadRegister;read.slave=1;read.address=0x130;read.length=2;
        const auto blockingId=controller.submit(read);check(blockingId!=0,"Blocking test read queued");
        check(waitFor([]{std::lock_guard<std::mutex> lock(gateMutex);return entered;}),"Backend is in bounded operation");
        check(controller.pending(blockingId)&&!controller.pending(0),"Pending query identifies executing requests without relying on last completion order");
        const auto busyStart=std::chrono::steady_clock::now();view=controller.snapshot();
        check(view.busy&&std::chrono::steady_clock::now()-busyStart<std::chrono::milliseconds(30),"Snapshot remains responsive during network wait");
        std::vector<uint64_t> queued;
        for(int i=0;i<120;++i) {output.generation=0;auto id=controller.submit(output);check(id!=0,"Normal queue accepts bounded capacity");queued.push_back(id);}
        check(controller.submit(output)==0,"Normal queue overflow explicitly rejected");
        Command stop;stop.kind=CommandKind::Stop;const auto stopId=controller.submit(stop);
        check(stopId!=0,"Reserved capacity accepts priority Stop under full normal queue");
        check(controller.pending(stopId)&&controller.pending(queued.front()),"Pending query covers both priority and normal queues");
        Command disconnect;disconnect.kind=CommandKind::Disconnect;const auto disconnectId=controller.submit(disconnect);
        check(disconnectId!=0,"Reserved capacity accepts priority Disconnect");
        {std::lock_guard<std::mutex> lock(gateMutex);released=true;}gate.notify_all();
        check(waitFor([&]{auto s=controller.snapshot();return !s.connected&&s.completed==queued.back()&&!s.busy;}),"Disconnect runs first and queued previous-session commands drain as rejected");
        view=controller.snapshot();check(view.slaves.empty()&&view.generation>scan.generation,"Disconnected snapshot contains no stale device data");
        check(!controller.pending(blockingId)&&!controller.pending(stopId)&&!controller.pending(queued.back()),"Completed and drained requests are no longer pending");
        check(view.logs.size()<=500&&view.logs.size()>120,"Bounded command result history retained");
        {
            auto quitting=std::make_unique<Controller>();
            check(waitFor([&]{return !quitting->snapshot().adapters.empty();}),"Shutdown test worker initializes");
            scan.generation=0;scan.connection.cycleUs=100000;
            const auto scanId=quitting->submit(scan);
            check(scanId&&waitFor([&]{Result result;return quitting->result(scanId,result)&&result.ok;}),"Shutdown test bus scanned");
            state.state=AlState::Op;state.generation=0;observedCycles=0;
            const auto stateId=quitting->submit(state);
            check(stateId&&waitFor([]{return observedCycles.load()>0;}),"Shutdown test enters a long cycle wait");
            const auto exitStart=std::chrono::steady_clock::now();
            quitting.reset();
            check(std::chrono::steady_clock::now()-exitStart<std::chrono::milliseconds(80),"Shutdown interrupts a 100 ms cycle wait");
        }
        std::cout<<checks<<" controller checks passed.\n";return 0;
    } catch(const std::exception& error) {
        {std::lock_guard<std::mutex> lock(gateMutex);released=true;}gate.notify_all();
        std::cerr<<"Controller check failed: "<<error.what()<<'\n';return 1;
    }
}
