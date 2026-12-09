// C23's [[maybe_unused]] quiets a set parameter as GNU's unused does (#4675), in either position.
int marked_before([[maybe_unused]] int x) { x = 1; return 0; }
int marked_after(int x [[maybe_unused]], int y) { x = 1; y = 2; return 0; }
int plain(int x) { x = 1; return 0; }
