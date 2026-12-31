// keymap: the keyboard layout for the time before the desktop, when an encrypted disk asks for its passphrase.
//   keymap make LAYOUT VARIANT > FILE    works out what each key types, from the same tables the desktop uses
//   keymap load FILE                     hands that to the kernel; runs in the initramfs, so it needs nothing but the C library
// The file holds one line per key and level: table, key, value.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <fcntl.h>
#include <linux/kd.h>
#include <linux/keyboard.h>
#include <sys/ioctl.h>
#include <unistd.h>

static int make(const char* layout, const char* variant) {
  void* lib = dlopen("libxkbcommon.so.0", RTLD_NOW);
  if (!lib) { fprintf(stderr, "%s\n", dlerror()); return 1; }
  struct Names { const char *rules, *model, *layout, *variant, *options; } names{"evdev", "pc105", layout, variant, ""};
#define TAKE(ret, name, ...) auto name = (ret(*)(__VA_ARGS__))dlsym(lib, "xkb_" #name); if (!name) return 1
  TAKE(void*, context_new, int);
  TAKE(void*, keymap_new_from_names, void*, const Names*, int);
  TAKE(void*, state_new, void*);
  TAKE(int, state_update_mask, void*, unsigned, unsigned, unsigned, unsigned, unsigned, unsigned);
  TAKE(unsigned, state_key_get_one_sym, void*, unsigned);
  TAKE(unsigned, keysym_to_utf32, unsigned);
  TAKE(unsigned, keymap_mod_get_index, void*, const char*);
  void* c = context_new(0);
  void* m = c ? keymap_new_from_names(c, &names, 0) : nullptr;
  void* s = m ? state_new(m) : nullptr;
  if (!s) return 1;
  unsigned shift = keymap_mod_get_index(m, "Shift"), third = keymap_mod_get_index(m, "Mod5");
  for (unsigned table = 0; table < 4; table++) {  // the kernel's own numbers: 1 is Shift, 2 is AltGr
    unsigned mods = (table & 1 ? 1u << shift : 0) | (table & 2 && third < 32 ? 1u << third : 0);
    state_update_mask(s, mods, 0, 0, 0, 0, 0);
    for (unsigned key = 2; key < 90; key++) {
      if (key == 14 || key == 15 || key == 28 || (key >= 55 && key <= 85)) continue;  // Backspace, Tab, Enter, the number pad and others stay as they are
      unsigned sym = state_key_get_one_sym(s, key + 8), ch = keysym_to_utf32(sym), v = 0;
      if (sym >= 0xfe50 && sym <= 0xfe53) v = K(KT_DEAD, sym - 0xfe50);       // grave, acute, circumflex, tilde
      else if (sym == 0xfe57) v = K(KT_DEAD, 4);                              // diaeresis
      else if (ch < 32 || ch == 127 || ch >= 0xf000) continue;
      else if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z')) v = K(KT_LETTER, ch);
      else v = ch < 128 ? K(KT_LATIN, ch) : ch ^ 0xf000;
      printf("%u %u %u\n", table, key, v);
    }
  }
  return 0;
}

static int load(const char* file) {
  FILE* f = fopen(file, "r");
  int tty = open("/dev/tty0", O_RDWR | O_NOCTTY | O_CLOEXEC);
  if (!f || tty < 0) return 1;
  unsigned table, key, value;
  int bad = 0;
  while (fscanf(f, "%u %u %u", &table, &key, &value) == 3) {
    kbentry e{(unsigned char)table, (unsigned char)key, (unsigned short)value};
    bad |= ioctl(tty, KDSKBENT, &e) != 0;
  }
  return bad;
}

int main(int argc, char** argv) {
  if (argc == 4 && !strcmp(argv[1], "make")) return make(argv[2], argv[3]);
  if (argc == 3 && !strcmp(argv[1], "load")) return load(argv[2]);
  fprintf(stderr, "Usage: keymap make LAYOUT VARIANT | load FILE\n");
  return 2;
}
