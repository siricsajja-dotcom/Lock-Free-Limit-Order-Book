CXX      ?= g++
CXXFLAGS ?= -O3 -march=native -std=c++20 -Wall -Wextra -Iinclude
LDFLAGS  ?= -pthread

.PHONY: all demo bench test clean

all: demo bench test

demo: bin/demo
bench: bin/bench_run
test: bin/test_order_book bin/test_spsc_queue
	./bin/test_order_book
	./bin/test_spsc_queue

bin:
	mkdir -p bin

bin/demo: src/main.cpp include/*.hpp | bin
	$(CXX) $(CXXFLAGS) src/main.cpp -o bin/demo

bin/bench_run: bench/benchmark.cpp include/*.hpp | bin
	$(CXX) $(CXXFLAGS) bench/benchmark.cpp -o bin/bench_run

bin/test_order_book: tests/test_order_book.cpp include/*.hpp | bin
	$(CXX) $(CXXFLAGS) tests/test_order_book.cpp -o bin/test_order_book

bin/test_spsc_queue: tests/test_spsc_queue.cpp include/*.hpp | bin
	$(CXX) $(CXXFLAGS) $(LDFLAGS) tests/test_spsc_queue.cpp -o bin/test_spsc_queue

clean:
	rm -rf bin
