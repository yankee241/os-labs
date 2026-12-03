.PHONY: all clean

all: server

server: server.cpp
	g++ -std=c++17 -Wall -Wextra -pedantic -O2 -o server server.cpp

clean:
	rm -f server
