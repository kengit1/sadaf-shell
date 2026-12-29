# Compiler and flags
CXX = g++
CXXFLAGS = -Wall -g -std=c++11

# Target executable
TARGET = myshell

# Object files
OBJS = command.o tokenizer.o

# Default rule
all: $(TARGET)

# Link the object files to create the executable
$(TARGET): $(OBJS)
	$(CXX) $(CXXFLAGS) -o $(TARGET) $(OBJS)

# Compile command.cc
command.o: command.cc command.h tokenizer.h
	$(CXX) $(CXXFLAGS) -c command.cc

# Compile tokenizer.cc
tokenizer.o: tokenizer.cc tokenizer.h
	$(CXX) $(CXXFLAGS) -c tokenizer.cc

# Clean up build artifacts
.PHONY: clean
clean:
	rm -f $(OBJS) $(TARGET)