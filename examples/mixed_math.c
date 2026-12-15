// Mixed int/float arithmetic, implicit widening, and control flow example.

float celsius_to_fahrenheit(float c) {
    return c * 9 / 5 + 32;
}

int main() {
    int count = 4;
    int step = 0;
    float sum = 0;

    while (step < count) {
        int c = step * 10;
        float f = celsius_to_fahrenheit(c);
        print(f);
        sum = sum + f;
        step = step + 1;
    }

    float average = sum / count;
    print(average);
    return 0;
}
