#include "square.h"
struct shape square(int side) { struct shape s = { "square", side * side }; return s; }
