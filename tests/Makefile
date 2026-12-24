CC ?= cc
CXX ?= c++
CXXFLAGS ?= -O2 -std=c++14 -w
CFLAGS ?= -O2 -std=c11 -Wall -Wextra -Werror
CPPFLAGS += -I../source
LDLIBS += -lm
RSP_CPP := ../source/rsp.cpp ../third_party/parallel-rsp/rsp/vfunctions.cpp ../third_party/parallel-rsp/arch/simd/rsp/rsp_core.cpp ../third_party/parallel-rsp/rsp/ls.cpp ../third_party/parallel-rsp/rsp/cp0.cpp ../third_party/parallel-rsp/rsp/cp2.cpp ../third_party/parallel-rsp/rsp/reciprocal.cpp
RSP_CPPFLAGS := -I../third_party/parallel-rsp -I../third_party/parallel-rsp/arch/simd/rsp

.PHONY: all test clean
all: test_core test_rsp

test_core: test_core.c ../source/rom.c ../source/machine.c ../source/cpu.c rdp_vulkan_stubs.c rsp_stubs.c audio_stubs.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $^ $(LDLIBS) -o $@

test_rsp: test_rsp.cpp $(RSP_CPP) machine_test.o rdp_vulkan_stubs.c audio_stubs.c
	$(CXX) $(CXXFLAGS) $(CPPFLAGS) $(RSP_CPPFLAGS) $^ $(LDLIBS) -o $@

machine_test.o: ../source/machine.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

test: test_core test_rsp
	./test_core
	./test_rsp

clean:
	rm -f test_core test_rsp machine_test.o
