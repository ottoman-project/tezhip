// Control flow: nested loops with break and continue, while, do-while, if chains, short circuits with
// effects, early returns.
attribute vec4 position;
uniform int count;
varying float v_value;
float calls = 0.0;
bool bump(float amount) { calls += amount; return calls > 2.0; }
float classify(float x) {
    if (x < 0.0) return -1.0;
    else if (x > 1.0) return 2.0;
    return x;
}
void main() {
    float total = 0.0;
    for (int i = 0; i < 8; i++) {
        if (i == count) break;
        for (int j = 0; j < 4; ++j) {
            if (j == 2) continue;
            total += float(i * j);
        }
    }
    int k = 0;
    while (k < 3) { k++; total -= 0.5; }
    do { total *= 0.5; k--; } while (k > 0);
    if (total > 10.0 && bump(1.0)) total = 10.0;
    if (total < 0.0 || bump(2.0)) total = classify(total);
    v_value = total > 5.0 ? classify(total) : calls;
    gl_Position = position;
}
