# SmogCast serial baseline - CC425 PDC Phase 1
# Usage:  make            build serial + tests + bandwidth
#         make test       build and run the verification suite
#         make run        run tier S with 16 members
#         make profile    gprof profile of tier M (1 member)
#         make clean
# Recipe lines start with ">" instead of a TAB, so copy-paste cannot break them.

.RECIPEPREFIX = >

CXX      ?= g++
CXXFLAGS ?= -O2 -std=c++17 -Wall -Wextra
SRC       = src/model.cpp src/forecast.cpp
HDR       = src/smogcast.h

all: serial tests bandwidth

serial: src/serial.cpp $(SRC) $(HDR)
> $(CXX) $(CXXFLAGS) -o $@ src/serial.cpp $(SRC)

tests: src/tests.cpp $(SRC) $(HDR)
> $(CXX) $(CXXFLAGS) -o $@ src/tests.cpp $(SRC)

bandwidth: src/bandwidth.cpp
> $(CXX) $(CXXFLAGS) -o $@ src/bandwidth.cpp

test: tests
> ./tests

run: serial
> ./serial --tier S --members 16 --seed 2026 --out out_S

profile: src/serial.cpp $(SRC) $(HDR)
> $(CXX) $(CXXFLAGS) -pg -o serial_prof src/serial.cpp $(SRC)
> ./serial_prof --tier M --members 1 --out out_prof --quiet
> mkdir -p profile
> gprof -b ./serial_prof gmon.out > profile/gprof_M_1member.txt
> @echo "Profile written to profile/gprof_M_1member.txt"

clean:
> rm -f serial tests bandwidth serial_prof gmon.out *.exe
> rm -rf out_S out_M out_prof

.PHONY: all test run profile clean
