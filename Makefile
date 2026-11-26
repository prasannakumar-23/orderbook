CXX ?= g++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Iinclude
.PHONY: all check asan bench trace clean
all: obsim tests_bin
obsim: src/obsim.cpp include/*.h
	$(CXX) $(CXXFLAGS) src/obsim.cpp -o obsim
tests_bin: tests/tests.cpp include/*.h
	$(CXX) $(CXXFLAGS) tests/tests.cpp -o tests_bin
check: tests_bin
	./tests_bin
asan:
	$(CXX) -std=c++17 -O1 -g -fsanitize=address,undefined -Iinclude tests/tests.cpp -o tests_asan && ./tests_asan
bench: obsim
	./obsim bench
trace: obsim
	./obsim trace > docs/trace.json
clean:
	rm -f obsim tests_bin tests_asan
