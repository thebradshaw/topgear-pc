
#ifndef SNES_H
#define SNES_H

#include <stdint.h>
#include <stdbool.h>

typedef struct Snes Snes;

#include "cpu.h"
#include "apu.h"
#include "dma.h"
#include "ppu.h"
#include "cart.h"
#include "input.h"
#include "statehandler.h"

struct Snes {
  Cpu* cpu;
  Apu* apu;
  // Top Gear port: a music-only copy of the sound chip (or NULL), see snes_setMusicKeep
  Apu* apuMusic;
  bool musicSynced; // apuMusic is a running copy (else the real chip is heard)
  uint8_t musicQueue[8][16]; // commands the real chip has received and the copy not yet
  int musicQueueHead, musicQueueCount;
  Ppu* ppu;
  Dma* dma;
  Cart* cart;
  bool palTiming;
  // input
  Input* input1;
  Input* input2;
  // ram
  uint8_t ram[0x20000];
  uint32_t ramAdr;
  // frame timing
  uint16_t hPos;
  uint16_t vPos;
  uint32_t frames;
  uint64_t cycles;
  uint64_t syncCycle;
  // cpu handling
  double apuCatchupCycles;
  // nmi / irq
  bool hIrqEnabled;
  bool vIrqEnabled;
  bool nmiEnabled;
  uint16_t hTimer;
  uint16_t vTimer;
  bool inNmi;
  bool irqCondition;
  bool inIrq;
  bool inVblank;
  // joypad handling
  uint16_t portAutoRead[4]; // as read by auto-joypad read
  bool autoJoyRead;
  uint16_t autoJoyTimer; // times how long until reading is done
  bool ppuLatch;
  // multiplication/division
  uint8_t multiplyA;
  uint16_t multiplyResult;
  uint16_t divideA;
  uint16_t divideResult;
  // misc
  bool fastMem;
  uint8_t openBus;
  // topgear-pc: called for every A-bus read by the CPU or DMA (NULL when unused)
  void (*readHook)(void* ctx, uint32_t adr, uint8_t val);
  void* readHookCtx;
  // Optional: a value to read instead of the hardware's (-1: the hardware's).
  int (*readReplay)(void* ctx, uint32_t adr);
  void* readReplayCtx;
  // topgear-pc: called for every A-bus write by the CPU or DMA (NULL when unused)
  void (*writeHook)(void* ctx, uint32_t adr, uint8_t val);
  // topgear-pc: called for every B-bus write made by HDMA (NULL when unused); the
  // lockstep checker replays these, since they depend on time rather than on the code
  void (*hdmaWriteHook)(void* ctx, uint8_t adr, uint8_t val);
  bool inHdma;
  int32_t dmaWram; // Top Gear port: the work RAM address a DMA byte came from, or -1
};

Snes* snes_init(void);
void snes_free(Snes* snes);
void snes_reset(Snes* snes, bool hard);
void snes_handleState(Snes* snes, StateHandler* sh);
void snes_runFrame(Snes* snes);
// used by dma, cpu
void snes_runCycles(Snes* snes, int cycles);
void snes_syncCycles(Snes* snes, bool start, int syncCycles);
uint8_t snes_readBBus(Snes* snes, uint8_t adr);
void snes_writeBBus(Snes* snes, uint8_t adr, uint8_t val);
uint8_t snes_read(Snes* snes, uint32_t adr);
void snes_write(Snes* snes, uint32_t adr, uint8_t val);
void snes_cpuIdle(void* mem, bool waiting);
uint8_t snes_cpuRead(void* mem, uint32_t adr);
void snes_cpuWrite(void* mem, uint32_t adr, uint8_t val);
// debugging
void snes_runCpuCycle(Snes* snes);
void snes_runSpcCycle(Snes* snes);

// snes_other.c functions:

enum { pixelFormatXRGB = 0, pixelFormatRGBX = 1 };

bool snes_loadRom(Snes* snes, const uint8_t* data, int length);
void snes_setButtonState(Snes* snes, int player, int button, bool pressed);
void snes_setPixelFormat(Snes* snes, int pixelFormat);
void snes_setPixels(Snes* snes, uint8_t* pixelData);
// Top Gear port: runs a second, music-only copy of the sound chip beside the real one,
// fed the same commands, and plays it with the real chip's sound effects mixed in.
void snes_setMusicKeep(Snes* snes, bool on);
void snes_setSamples(Snes* snes, int16_t* sampleData, int samplesPerFrame);
// Firmware for a LoROM DSP chip (8192 bytes); false if not valid. Call after snes_loadRom.
bool snes_setDspFirmware(Snes* snes, const uint8_t* data, int size);
// Fits the DSP-4 done in C (no firmware needed); snes_setDspFirmware replaces it.
void snes_useDsp4(Snes* snes);
// Runs the DSP chip until it is ready for the next transfer (for code translated to C).
void snes_dspSync(Snes* snes, bool forRead);
int snes_saveBattery(Snes* snes, uint8_t* data);
bool snes_loadBattery(Snes* snes, uint8_t* data, int size);
int snes_saveState(Snes* snes, uint8_t* data);
bool snes_loadState(Snes* snes, uint8_t* data, int size);

#endif
