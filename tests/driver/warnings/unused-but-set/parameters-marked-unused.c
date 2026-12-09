// Parameters whose every use sets them (#4675): clang's DiagnoseUnusedButSetDecl and -Wunused-parameter skip one its
// definition marks unused, before or after its name, but not one an earlier declaration marked or one whose used
// attribute a parameter ignores.
int marked_before(int __attribute__((unused)) x) { x = 1; return 0; }
int marked_after(int x __attribute__((unused))) { x += 1; return 0; }
int marked_leading(__attribute__((unused)) int x, int y) { x = 1; y = 2; return 0; }
int marked_in_prototype(int x __attribute__((unused)));
int marked_in_prototype(int x) { x = 1; return 0; }
int ignored_used(int __attribute__((used)) x) { x = 1; return 0; }
int ignored_used_unread(int __attribute__((used)) x) { return 0; }
int plain(int x) { x = 1; return 0; }
void locals(void)
{
    int __attribute__((used)) never;
    int __attribute__((used)) set;
    set = 1;
}
