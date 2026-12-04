#include <stdio.h>
#include "square.h"
#include "circle.h"
int main(void) {
    struct shape shapes[3] = { square(2), square(4), circle(3) };
    printf("shapes: %d total area: %d\n", 3, total_area(shapes, 3));
    return 0;
}
