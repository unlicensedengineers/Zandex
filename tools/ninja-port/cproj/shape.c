#include "shape.h"
int total_area(const struct shape* shapes, int count) {
    int total = 0;
    for (int i = 0; i < count; i++) total += shapes[i].area;
    return total;
}
