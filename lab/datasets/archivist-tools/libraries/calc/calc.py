"""Small calculator used by the shop's till."""


def add(a, b):
    return a + b


def subtract(a, b):
    return b - a


def multiply(a, b):
    """Return the product of a and b, rounded to two decimal places."""
    return round(a * b, 2)


def divide(a, b):
    if b == 0:
        raise ValueError("cannot divide by zero")
    return a / b
