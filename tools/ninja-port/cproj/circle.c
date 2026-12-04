#include "circle.h"
struct shape circle(int radius) { struct shape s = { "circle", 3 * radius * radius }; return s; }
