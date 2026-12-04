#ifndef SHAPE_H
#define SHAPE_H
struct shape { const char* name; int area; };
int total_area(const struct shape* shapes, int count);
#endif
