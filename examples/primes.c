// Prime number search demonstrating Phase 4.1 features:
// for, break, continue, %, ++, +=, bool, void, and multi-argument print.

bool is_prime(int n) {
    if (n < 2) {
        return false;
    }
    if (n == 2) {
        return true;
    }
    if (n % 2 == 0) {
        return false;
    }
    for (int d = 3; d * d <= n; d += 2) {
        if (n % d == 0) {
            return false;
        }
    }
    return true;
}

void report_prime(int index, int value) {
    print("prime", index, "=", value);
}

int main() {
    int count = 0;
    int sum = 0;

    for (int n = 2; n <= 30; n++) {
        if (!is_prime(n)) {
            continue;
        }
        ++count;
        sum += n;
        report_prime(count, n);
        if (count == 10) {
            break;
        }
    }

    print("total count:", count, "sum:", sum, "done:", count == 10);
    return count;
}
