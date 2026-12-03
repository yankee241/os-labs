.PHONY: all clean

all: monitor

monitor: monitor.cpp
	g++ -std=c++17 -Wall -Wextra -pedantic -O2 -pthread -o monitor monitor.cpp

clean:
	rm -f monitor
