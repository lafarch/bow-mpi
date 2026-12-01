CXX      = mpic++
CXXFLAGS = -O2 -std=c++17 -Wall
LDLIBS   = -lcurl

bow: src/bow.cpp
	$(CXX) $(CXXFLAGS) -o $@ $< $(LDLIBS)

clean:
	rm -f bow

.PHONY: clean
