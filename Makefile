CXX ?= g++
CXXFLAGS ?= -std=c++11 -Wall -Wextra -O2
TARGET := mt29f_new_sim
SRCS := main.cpp config_parser.cpp flash_hardware.cpp flash_event.cpp flash_core.cpp ftl.cpp flash_test.cpp
OBJS := $(SRCS:.cpp=.o)

.PHONY: all clean run

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CXX) $(CXXFLAGS) -o $@ $(OBJS)

%.o: %.cpp
	$(CXX) $(CXXFLAGS) -c $< -o $@

run: $(TARGET)
	./$(TARGET)

clean:
	rm -f $(OBJS) $(TARGET) mt29f_new_storage.bin
