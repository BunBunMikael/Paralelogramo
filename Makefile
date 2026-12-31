.SUFFIXES:

ifeq ($(strip $(DEVKITPRO)),)
$(error "Please set DEVKITPRO in your environment")
endif

TOPDIR ?= $(CURDIR)
include $(DEVKITPRO)/libnx/switch_rules

TARGET      := paralelogramo
BUILD       := build
SOURCES     := source
DATA        := data
INCLUDES    := include third_party/parallel-rsp third_party/parallel-rsp/arch/simd/rsp third_party/parallel-rdp/parallel-rdp third_party/parallel-rdp/Granite/vulkan third_party/parallel-rdp/Granite/vulkan/texture third_party/parallel-rdp/Granite/util third_party/parallel-rdp/Granite/third_party/volk third_party/parallel-rsp/lightning/include

APP_TITLE   := Paralelogramo
APP_AUTHOR  := BunBunMikael
APP_VERSION := 0.1.0

ARCH := -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE

CFLAGS   := -g -Wall -Wextra -O2 -ffunction-sections -fdata-sections $(ARCH)
CFLAGS   += $(INCLUDE) -D__SWITCH__ -DHAVE_MMAP=1
CXXFLAGS := $(CFLAGS) -DPARALLEL_RSP_LIGHTNING -DPARALLEL_INTEGRATION -DHAVE_MMAP=1 -fno-rtti -fno-exceptions -pthread -fwrapv -Wno-unused-parameter -Wno-missing-field-initializers -include $(TOPDIR)/source/volk_rename.h
ASFLAGS  := -g $(ARCH)
LDFLAGS  = -specs=$(DEVKITPRO)/libnx/switch.specs -g $(ARCH) -Wl,-Map,$(notdir $*.map)

LIBS    := -lvulkan -lnx -lm -lstdc++ -lelf -lexpat -lz -lzstd -ldl -lrt -lutil -pthread
LIBDIRS := $(PORTLIBS) $(LIBNX)

ifneq ($(BUILD),$(notdir $(CURDIR)))

export OUTPUT := $(CURDIR)/$(TARGET)
export TOPDIR := $(CURDIR)
export VPATH := $(foreach dir,$(SOURCES),$(CURDIR)/$(dir)) $(foreach dir,$(DATA),$(CURDIR)/$(dir)) $(CURDIR)/third_party/parallel-rsp/rsp $(CURDIR)/third_party/parallel-rsp/arch/simd/rsp $(CURDIR)/third_party/parallel-rdp/parallel-rdp $(CURDIR)/third_party/parallel-rdp/Granite/vulkan $(CURDIR)/third_party/parallel-rdp/Granite/vulkan/texture $(CURDIR)/third_party/parallel-rdp/Granite/util $(CURDIR)/third_party/parallel-rdp/Granite/third_party/volk $(CURDIR)/third_party/parallel-rsp/lightning/lib
export DEPSDIR := $(CURDIR)/$(BUILD)

CFILES   := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c))) volk.c jit_aarch64.c jit_aarch64-cpu.c jit_aarch64-fpu.c jit_aarch64-sz.c aarch64-logical-immediates.c jit_disasm.c jit_memory.c jit_names.c jit_note.c jit_print.c jit_size.c lightning.c
# Compile Volk with the same symbol-renaming header used by the Granite C++ sources.
volk.o: CFLAGS += -include $(TOPDIR)/source/volk_rename.h
CPPFILES := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.cpp))) vfunctions.cpp rsp_core.cpp rsp_jit.cpp jit_allocator.cpp ls.cpp cp2.cpp reciprocal.cpp command_ring.cpp rdp_device.cpp rdp_dump_write.cpp rdp_renderer.cpp video_interface.cpp buffer.cpp buffer_pool.cpp command_buffer.cpp command_pool.cpp context.cpp cookie.cpp descriptor_set.cpp device.cpp event_manager.cpp fence.cpp fence_manager.cpp image.cpp indirect_layout.cpp memory_allocator.cpp pipeline_event.cpp query_pool.cpp render_pass.cpp sampler.cpp semaphore.cpp semaphore_manager.cpp shader.cpp texture_format.cpp arena_allocator.cpp logging.cpp thread_id.cpp aligned_alloc.cpp timer.cpp timeline_trace_file.cpp environment.cpp thread_name.cpp string_helpers.cpp
SFILES   := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.s)))
BINFILES := $(foreach dir,$(DATA),$(notdir $(wildcard $(dir)/*.*)))

ifeq ($(strip $(CPPFILES)),)
export LD := $(CC)
else
export LD := $(CXX)
endif

export OFILES_BIN := $(addsuffix .o,$(BINFILES))
export OFILES_SRC := $(CPPFILES:.cpp=.o) $(CFILES:.c=.o) $(SFILES:.s=.o)
export OFILES := $(OFILES_BIN) $(OFILES_SRC)
export HFILES_BIN := $(addsuffix .h,$(subst .,_,$(BINFILES)))
export INCLUDE := $(foreach dir,$(INCLUDES),-I$(CURDIR)/$(dir)) $(foreach dir,$(LIBDIRS),-I$(dir)/include) -I$(CURDIR)/$(BUILD)
export LIBPATHS := $(foreach dir,$(LIBDIRS),-L$(dir)/lib)

.PHONY: all clean
all: $(BUILD)

$(BUILD):
	@mkdir -p $@
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

clean:
	@rm -rf $(BUILD) $(TARGET).nro $(TARGET).nacp $(TARGET).elf

else

DEPENDS := $(OFILES:.o=.d)

.PHONY: all
all: $(OUTPUT).nro

$(OUTPUT).nro: $(OUTPUT).elf $(OUTPUT).nacp
$(OUTPUT).elf: $(OFILES)

$(OFILES_SRC): $(HFILES_BIN)

%.bin.o %_bin.h: %.bin
	@echo $(notdir $<)
	@$(bin2o)

-include $(DEPENDS)

endif
