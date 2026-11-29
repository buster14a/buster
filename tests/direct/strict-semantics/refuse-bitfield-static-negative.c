// #3601 m5769, m6116: deleting a comma leaves subtraction, not unary minus.
struct Bits { unsigned value : 4; };
struct Bits object = { 3 - 4 };
