#include <dirent.h>
#include <errno.h>
#include <getopt.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define VERSION "1.0"

typedef enum {
  ENTRY_DIR,
  ENTRY_LINK,
  ENTRY_FILE,
  ENTRY_EXE,
  ENTRY_OTHER,
} EntryType;

typedef enum {
  SORT_TYPE,
  SORT_NAME,
  SORT_SIZE,
  SORT_MODIFIED,
} SortMode;

typedef enum {
  GIT_NONE,
  GIT_MODIFIED,
  GIT_STAGED,
  GIT_ADDED,
  GIT_DELETED,
  GIT_RENAMED,
  GIT_UNTRACKED,
  GIT_IGNORED,
  GIT_CONFLICT,
} GitStatus;

typedef struct {
  char *name;
  char *link_target;
  size_t name_len;
  off_t size;
  off_t dir_size;
  int dir_size_known;
  size_t dir_items;
  int dir_readable;
  mode_t mode;
  time_t modified;
  EntryType type;
  GitStatus git_status;
  const char *kind;
} Entry;

typedef struct {
  Entry *items;
  size_t len;
  size_t cap;
} EntryList;

typedef struct {
  EntryList *entries;
  char **paths;
  size_t *indexes;
  size_t len;
  size_t next;
  int show_all;
  pthread_mutex_t mutex;
} DirStatsQueue;

static SortMode sort_mode = SORT_TYPE;
static int reverse_sort = 0;

static char *copy_string(const char *value) {
  size_t len = strlen(value) + 1;
  char *copy = malloc(len);
  if (copy == NULL) {
    return NULL;
  }
  memcpy(copy, value, len);
  return copy;
}

static char *shell_quote(const char *value) {
  size_t len = 2;

  for (const char *cursor = value; *cursor; cursor++) {
    len += *cursor == '\'' ? 4 : 1;
  }

  char *quoted = malloc(len + 1);
  if (quoted == NULL) {
    return NULL;
  }

  char *out = quoted;
  *out++ = '\'';
  for (const char *cursor = value; *cursor; cursor++) {
    if (*cursor == '\'') {
      memcpy(out, "'\\''", 4);
      out += 4;
    } else {
      *out++ = *cursor;
    }
  }
  *out++ = '\'';
  *out = '\0';
  return quoted;
}

static const char *type_label(EntryType type) {
  switch (type) {
  case ENTRY_DIR:
    return "dir";
  case ENTRY_LINK:
    return "link";
  case ENTRY_EXE:
    return "exe";
  case ENTRY_FILE:
    return "file";
  case ENTRY_OTHER:
    return "other";
  }
  return "other";
}

static int type_rank(EntryType type) {
  switch (type) {
  case ENTRY_DIR:
    return 0;
  case ENTRY_LINK:
    return 1;
  case ENTRY_EXE:
    return 2;
  case ENTRY_FILE:
    return 3;
  case ENTRY_OTHER:
    return 4;
  }
  return 4;
}

static char name_suffix(EntryType type) {
  switch (type) {
  case ENTRY_DIR:
    return '/';
  case ENTRY_LINK:
    return '@';
  case ENTRY_EXE:
    return '*';
  default:
    return '\0';
  }
}

static const char *detect_kind(const char *name, EntryType type) {
  const char *ext = strrchr(name, '.');

  if (type == ENTRY_DIR) {
    if (strcmp(name, ".git") == 0) {
      return "git";
    }
    return "dir";
  }
  if (type == ENTRY_LINK) {
    return "link";
  }
  if (type == ENTRY_EXE) {
    return "binary";
  }
  if (type == ENTRY_OTHER) {
    return "other";
  }

  if (ext == NULL || ext == name) {
    return "file";
  }
  ext++;

  if (strcmp(ext, "c") == 0 || strcmp(ext, "h") == 0) {
    return "c";
  }
  if (strcmp(ext, "js") == 0 || strcmp(ext, "jsx") == 0) {
    return "js";
  }
  if (strcmp(ext, "ts") == 0 || strcmp(ext, "tsx") == 0) {
    return "ts";
  }
  if (strcmp(ext, "json") == 0 || strcmp(ext, "jsonc") == 0) {
    return "json";
  }
  if (strcmp(ext, "md") == 0 || strcmp(ext, "markdown") == 0) {
    return "markdown";
  }
  if (strcmp(ext, "png") == 0 || strcmp(ext, "jpg") == 0 || strcmp(ext, "jpeg") == 0 ||
      strcmp(ext, "gif") == 0 || strcmp(ext, "svg") == 0 || strcmp(ext, "webp") == 0) {
    return "image";
  }
  if (strcmp(ext, "mp4") == 0 || strcmp(ext, "mov") == 0 || strcmp(ext, "webm") == 0 ||
      strcmp(ext, "mkv") == 0) {
    return "video";
  }
  if (strcmp(ext, "mp3") == 0 || strcmp(ext, "wav") == 0 || strcmp(ext, "flac") == 0 ||
      strcmp(ext, "ogg") == 0) {
    return "audio";
  }
  if (strcmp(ext, "zip") == 0 || strcmp(ext, "tar") == 0 || strcmp(ext, "gz") == 0 ||
      strcmp(ext, "xz") == 0 || strcmp(ext, "7z") == 0) {
    return "archive";
  }
  if (strcmp(ext, "sh") == 0 || strcmp(ext, "bash") == 0 || strcmp(ext, "zsh") == 0) {
    return "shell";
  }
  if (strcmp(ext, "py") == 0) {
    return "python";
  }
  if (strcmp(ext, "rs") == 0) {
    return "rust";
  }
  if (strcmp(ext, "go") == 0) {
    return "go";
  }
  if (strcmp(ext, "html") == 0 || strcmp(ext, "css") == 0) {
    return ext;
  }

  return "file";
}

static const char *entry_icon(const Entry *entry) {
  if (strcmp(entry->kind, "c") == 0) {
    return "";
  }
  if (strcmp(entry->kind, "json") == 0) {
    return "{}";
  }
  if (strcmp(entry->kind, "markdown") == 0) {
    return "📝";
  }
  if (strcmp(entry->kind, "image") == 0) {
    return "🖼️";
  }
  if (strcmp(entry->kind, "archive") == 0) {
    return "📦";
  }
  if (strcmp(entry->kind, "git") == 0) {
    return "";
  }

  switch (entry->type) {
  case ENTRY_DIR:
    return "📁";
  case ENTRY_LINK:
    return "🔗";
  case ENTRY_EXE:
    return "⚙️";
  case ENTRY_FILE:
    return "📄";
  case ENTRY_OTHER:
    return "◆";
  }
  return "◆";
}

static const char *entry_color(EntryType type, int use_color) {
  if (!use_color) {
    return "";
  }

  switch (type) {
  case ENTRY_DIR:
    return "\033[34m";
  case ENTRY_LINK:
    return "\033[36m";
  case ENTRY_EXE:
    return "\033[32m";
  case ENTRY_OTHER:
    return "\033[35m";
  case ENTRY_FILE:
    return "";
  }
  return "";
}

static const char *git_color(GitStatus status, int use_color) {
  if (!use_color) {
    return "";
  }

  switch (status) {
  case GIT_CONFLICT:
  case GIT_DELETED:
    return "\033[31m";
  case GIT_MODIFIED:
  case GIT_STAGED:
  case GIT_ADDED:
  case GIT_RENAMED:
    return "\033[33m";
  case GIT_UNTRACKED:
    return "\033[36m";
  case GIT_IGNORED:
    return "\033[2m";
  case GIT_NONE:
    return "";
  }
  return "";
}

static const char *color_reset(int use_color) { return use_color ? "\033[0m" : ""; }

static int should_use_color(void) {
  return isatty(STDOUT_FILENO) && getenv("NO_COLOR") == NULL;
}

static size_t terminal_width(void) {
  struct winsize size;
  const char *columns = getenv("COLUMNS");

  if (columns != NULL && columns[0] != '\0') {
    long value = strtol(columns, NULL, 10);
    if (value > 0) {
      return (size_t)value;
    }
  }

  if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &size) == 0 && size.ws_col > 0) {
    return size.ws_col;
  }

  return 0;
}

static void format_display_name(const Entry *entry, char *buffer, size_t buffer_size,
                                size_t max_width) {
  char suffix = name_suffix(entry->type);
  size_t target_len = entry->link_target == NULL ? 0 : strlen(entry->link_target) + 4;
  size_t full_len = entry->name_len + (suffix ? 1 : 0) + target_len;

  if (buffer_size == 0) {
    return;
  }

  if (max_width == 0 || full_len <= max_width || buffer_size <= 4) {
    if (suffix) {
      if (entry->link_target != NULL) {
        snprintf(buffer, buffer_size, "%s%c -> %s", entry->name, suffix,
                 entry->link_target);
      } else {
        snprintf(buffer, buffer_size, "%s%c", entry->name, suffix);
      }
    } else {
      snprintf(buffer, buffer_size, "%s", entry->name);
    }
    return;
  }

  if (max_width <= 3) {
    snprintf(buffer, buffer_size, "...");
    return;
  }

  snprintf(buffer, buffer_size, "%.*s...", (int)(max_width - 3), entry->name);
}

static const char *git_status_label(GitStatus status) {
  switch (status) {
  case GIT_NONE:
    return "-";
  case GIT_MODIFIED:
    return "modified";
  case GIT_STAGED:
    return "staged";
  case GIT_ADDED:
    return "added";
  case GIT_DELETED:
    return "deleted";
  case GIT_RENAMED:
    return "renamed";
  case GIT_UNTRACKED:
    return "new";
  case GIT_IGNORED:
    return "ignored";
  case GIT_CONFLICT:
    return "conflict";
  }
  return "-";
}

static const char *git_status_json(GitStatus status) {
  return status == GIT_NONE ? "clean" : git_status_label(status);
}

static int git_status_rank(GitStatus status) {
  switch (status) {
  case GIT_CONFLICT:
    return 8;
  case GIT_DELETED:
    return 7;
  case GIT_MODIFIED:
    return 6;
  case GIT_STAGED:
    return 5;
  case GIT_ADDED:
    return 4;
  case GIT_RENAMED:
    return 3;
  case GIT_UNTRACKED:
    return 2;
  case GIT_IGNORED:
    return 1;
  case GIT_NONE:
    return 0;
  }
  return 0;
}

static GitStatus parse_git_status(char index_status, char worktree_status) {
  if (index_status == '?' && worktree_status == '?') {
    return GIT_UNTRACKED;
  }
  if (index_status == '!' && worktree_status == '!') {
    return GIT_IGNORED;
  }
  if (index_status == 'U' || worktree_status == 'U' ||
      (index_status == 'A' && worktree_status == 'A') ||
      (index_status == 'D' && worktree_status == 'D')) {
    return GIT_CONFLICT;
  }
  if (index_status == 'D' || worktree_status == 'D') {
    return GIT_DELETED;
  }
  if (index_status == 'R' || worktree_status == 'R') {
    return GIT_RENAMED;
  }
  if (index_status == 'A' || worktree_status == 'A') {
    return GIT_ADDED;
  }
  if (worktree_status != ' ') {
    return GIT_MODIFIED;
  }
  if (index_status != ' ') {
    return GIT_STAGED;
  }
  return GIT_NONE;
}

static void format_size(off_t size, char *buffer, size_t buffer_size) {
  const char *units[] = {"B", "KB", "MB", "GB", "TB"};
  double value = (double)size;
  size_t unit = 0;

  while (value >= 1024.0 && unit < 4) {
    value /= 1024.0;
    unit++;
  }

  if (unit == 0) {
    snprintf(buffer, buffer_size, "%jd %s", (intmax_t)size, units[unit]);
  } else if (value < 10.0) {
    snprintf(buffer, buffer_size, "%.1f %s", value, units[unit]);
  } else {
    snprintf(buffer, buffer_size, "%.0f %s", value, units[unit]);
  }
}

static void format_dir_size(const Entry *entry, char *buffer, size_t buffer_size) {
  char size_buffer[32];

  if (!entry->dir_readable) {
    snprintf(buffer, buffer_size, "unreadable");
    return;
  }

  if (!entry->dir_size_known) {
    if (entry->dir_items == 0) {
      snprintf(buffer, buffer_size, "empty");
    } else if (entry->dir_items == 1) {
      snprintf(buffer, buffer_size, "1 file");
    } else {
      snprintf(buffer, buffer_size, "%zu files", entry->dir_items);
    }
    return;
  }

  format_size(entry->dir_size, size_buffer, sizeof(size_buffer));
  if (entry->dir_items == 0) {
    snprintf(buffer, buffer_size, "%s (empty)", size_buffer);
  } else if (entry->dir_items == 1) {
    snprintf(buffer, buffer_size, "%s (1 file)", size_buffer);
  } else {
    snprintf(buffer, buffer_size, "%s (%zu files)", size_buffer, entry->dir_items);
  }
}

static int scan_dir_size(const char *path, int show_all, size_t *count,
                         int count_immediate, off_t *total) {
  DIR *dir = opendir(path);
  struct dirent *entry;

  *total = 0;

  if (dir == NULL) {
    return 0;
  }

  while ((entry = readdir(dir)) != NULL) {
    char child_path[1024];
    struct stat st;

    if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
      continue;
    }
    if (!show_all && entry->d_name[0] == '.') {
      continue;
    }

    if (count_immediate) {
      (*count)++;
    }

    snprintf(child_path, sizeof(child_path), "%s/%s", path, entry->d_name);
    if (lstat(child_path, &st) == -1) {
      continue;
    }

    if (S_ISDIR(st.st_mode)) {
      off_t child_size = 0;
      if (scan_dir_size(child_path, show_all, count, 0, &child_size)) {
        *total += child_size;
      }
    } else {
      *total += st.st_size;
    }
  }

  closedir(dir);
  return 1;
}

static int count_dir_items(const char *path, int show_all, size_t *count) {
  DIR *dir = opendir(path);
  struct dirent *entry;

  *count = 0;
  if (dir == NULL) {
    return 0;
  }

  while ((entry = readdir(dir)) != NULL) {
    if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
      continue;
    }
    if (!show_all && entry->d_name[0] == '.') {
      continue;
    }
    (*count)++;
  }

  closedir(dir);
  return 1;
}

static int collect_dir_stats(const char *path, int show_all, size_t *count,
                             off_t *size) {
  *count = 0;
  *size = 0;
  return scan_dir_size(path, show_all, count, 1, size);
}

static char *join_path(const char *dir, const char *name) {
  size_t dir_len = strlen(dir);
  size_t name_len = strlen(name);
  int needs_slash = dir_len > 0 && dir[dir_len - 1] != '/';
  char *path = malloc(dir_len + (needs_slash ? 1 : 0) + name_len + 1);

  if (path == NULL) {
    return NULL;
  }

  snprintf(path, dir_len + (needs_slash ? 1 : 0) + name_len + 1, "%s%s%s", dir,
           needs_slash ? "/" : "", name);
  return path;
}

static char *read_link_target(const char *path) {
  char buffer[1024];
  ssize_t len = readlink(path, buffer, sizeof(buffer) - 1);

  if (len == -1) {
    return NULL;
  }
  buffer[len] = '\0';
  return copy_string(buffer);
}

static void *dir_stats_worker(void *data) {
  DirStatsQueue *queue = data;

  for (;;) {
    size_t index;

    pthread_mutex_lock(&queue->mutex);
    if (queue->next >= queue->len) {
      pthread_mutex_unlock(&queue->mutex);
      break;
    }
    index = queue->next++;
    pthread_mutex_unlock(&queue->mutex);

    Entry *entry = &queue->entries->items[queue->indexes[index]];
    entry->dir_readable = collect_dir_stats(queue->paths[index], queue->show_all,
                                            &entry->dir_items, &entry->dir_size);
    entry->dir_size_known = entry->dir_readable;
  }

  return NULL;
}

static void collect_dir_stats_parallel(const char *target_dir, EntryList *entries,
                                       int show_all) {
  long cpu_count = sysconf(_SC_NPROCESSORS_ONLN);
  size_t worker_count = cpu_count > 0 ? (size_t)cpu_count : 4;
  DirStatsQueue queue = {0};
  pthread_t *threads = NULL;

  if (worker_count > 8) {
    worker_count = 8;
  }

  queue.entries = entries;
  queue.show_all = show_all;
  queue.paths = calloc(entries->len, sizeof(*queue.paths));
  queue.indexes = calloc(entries->len, sizeof(*queue.indexes));
  if (queue.paths == NULL || queue.indexes == NULL) {
    free(queue.paths);
    free(queue.indexes);
    return;
  }

  for (size_t i = 0; i < entries->len; i++) {
    if (entries->items[i].type != ENTRY_DIR) {
      continue;
    }

    if (strcmp(entries->items[i].name, ".") == 0 ||
        strcmp(entries->items[i].name, "..") == 0) {
      char *path = join_path(target_dir, entries->items[i].name);
      if (path != NULL) {
        entries->items[i].dir_readable =
            count_dir_items(path, show_all, &entries->items[i].dir_items);
        free(path);
      }
      continue;
    }

    queue.paths[queue.len] = join_path(target_dir, entries->items[i].name);
    if (queue.paths[queue.len] != NULL) {
      queue.indexes[queue.len] = i;
      queue.len++;
    }
  }

  if (queue.len == 0) {
    free(queue.paths);
    free(queue.indexes);
    return;
  }

  if (queue.len == 1) {
    Entry *entry = &entries->items[queue.indexes[0]];
    entry->dir_readable = collect_dir_stats(queue.paths[0], show_all, &entry->dir_items,
                                            &entry->dir_size);
    entry->dir_size_known = entry->dir_readable;
    free(queue.paths[0]);
    free(queue.paths);
    free(queue.indexes);
    return;
  }

  if (worker_count > queue.len) {
    worker_count = queue.len;
  }

  threads = malloc(worker_count * sizeof(*threads));
  if (threads == NULL || pthread_mutex_init(&queue.mutex, NULL) != 0) {
    for (size_t i = 0; i < queue.len; i++) {
      free(queue.paths[i]);
    }
    free(threads);
    free(queue.paths);
    free(queue.indexes);
    return;
  }

  for (size_t i = 0; i < worker_count; i++) {
    if (pthread_create(&threads[i], NULL, dir_stats_worker, &queue) != 0) {
      worker_count = i;
      break;
    }
  }

  for (size_t i = 0; i < worker_count; i++) {
    pthread_join(threads[i], NULL);
  }

  pthread_mutex_destroy(&queue.mutex);
  for (size_t i = 0; i < queue.len; i++) {
    free(queue.paths[i]);
  }
  free(threads);
  free(queue.paths);
  free(queue.indexes);
}

static void format_permissions(mode_t mode, char *buffer, size_t buffer_size) {
  if (buffer_size < 10) {
    if (buffer_size > 0) {
      buffer[0] = '\0';
    }
    return;
  }

  buffer[0] = (mode & S_IRUSR) ? 'r' : '-';
  buffer[1] = (mode & S_IWUSR) ? 'w' : '-';
  buffer[2] = (mode & S_IXUSR) ? 'x' : '-';
  buffer[3] = (mode & S_IRGRP) ? 'r' : '-';
  buffer[4] = (mode & S_IWGRP) ? 'w' : '-';
  buffer[5] = (mode & S_IXGRP) ? 'x' : '-';
  buffer[6] = (mode & S_IROTH) ? 'r' : '-';
  buffer[7] = (mode & S_IWOTH) ? 'w' : '-';
  buffer[8] = (mode & S_IXOTH) ? 'x' : '-';
  buffer[9] = '\0';
}

static void format_modified_time(time_t modified, char *buffer, size_t buffer_size) {
  time_t now = time(NULL);
  double seconds = difftime(now, modified);

  if (seconds >= 0 && seconds < 60) {
    snprintf(buffer, buffer_size, "now");
  } else if (seconds >= 0 && seconds < 3600) {
    snprintf(buffer, buffer_size, "%.0fm ago", seconds / 60);
  } else if (seconds >= 0 && seconds < 86400) {
    snprintf(buffer, buffer_size, "%.0fh ago", seconds / 3600);
  } else if (seconds >= 0 && seconds < 604800) {
    snprintf(buffer, buffer_size, "%.0fd ago", seconds / 86400);
  } else {
    struct tm time_info;
    if (localtime_r(&modified, &time_info) == NULL) {
      snprintf(buffer, buffer_size, "-");
      return;
    }
    strftime(buffer, buffer_size, "%Y-%m-%d", &time_info);
  }
}

static int add_entry(EntryList *list, const char *name, const struct stat *st,
                     EntryType type, off_t dir_size, size_t dir_items, int dir_readable,
                     int dir_size_known, const char *link_target) {
  if (list->len == list->cap) {
    size_t next_cap = list->cap == 0 ? 32 : list->cap * 2;
    Entry *next = realloc(list->items, next_cap * sizeof(*next));
    if (next == NULL) {
      return -1;
    }
    list->items = next;
    list->cap = next_cap;
  }

  list->items[list->len].name = copy_string(name);
  if (list->items[list->len].name == NULL) {
    return -1;
  }
  list->items[list->len].link_target =
      link_target == NULL ? NULL : copy_string(link_target);
  if (link_target != NULL && list->items[list->len].link_target == NULL) {
    free(list->items[list->len].name);
    return -1;
  }
  list->items[list->len].name_len = strlen(name);
  list->items[list->len].size = st->st_size;
  list->items[list->len].dir_size = dir_size;
  list->items[list->len].dir_size_known = dir_size_known;
  list->items[list->len].dir_items = dir_items;
  list->items[list->len].dir_readable = dir_readable;
  list->items[list->len].mode = st->st_mode;
  list->items[list->len].modified = st->st_mtime;
  list->items[list->len].type = type;
  list->items[list->len].git_status = GIT_NONE;
  list->items[list->len].kind = detect_kind(name, type);
  list->len++;
  return 0;
}

static void apply_git_status(EntryList *list, const char *path, GitStatus status) {
  const char *name = strstr(path, " -> ");
  size_t name_len;

  if (name != NULL) {
    name += 4;
  } else {
    name = path;
  }

  if (name[0] == '\0') {
    return;
  }

  name_len = strcspn(name, "/");
  if (name_len == 0) {
    return;
  }

  for (size_t i = 0; i < list->len; i++) {
    if (list->items[i].name_len == name_len &&
        strncmp(list->items[i].name, name, name_len) == 0 &&
        git_status_rank(status) > git_status_rank(list->items[i].git_status)) {
      list->items[i].git_status = status;
      return;
    }
  }
}

static int load_git_statuses(const char *target_dir, EntryList *list) {
  char *quoted_dir;
  char *command;
  FILE *pipe;
  char line[4096];
  int exit_status;
  size_t command_len;

  if (list->len == 0) {
    return 0;
  }

  int has_git_target = 0;
  for (size_t i = 0; i < list->len; i++) {
    if (strcmp(list->items[i].name, ".") != 0 &&
        strcmp(list->items[i].name, "..") != 0) {
      has_git_target = 1;
      break;
    }
  }

  if (!has_git_target) {
    return 0;
  }

  quoted_dir = shell_quote(target_dir);

  if (quoted_dir == NULL) {
    return 0;
  }

  command_len = strlen("git -C  status --porcelain --ignored=matching "
                       "--untracked-files=normal -- . 2>/dev/null") +
                strlen(quoted_dir) + 1;
  command = malloc(command_len);
  if (command == NULL) {
    free(quoted_dir);
    return 0;
  }

  snprintf(command, command_len,
           "git -C %s status --porcelain --ignored=matching "
           "--untracked-files=normal -- . 2>/dev/null",
           quoted_dir);
  free(quoted_dir);

  pipe = popen(command, "r");
  free(command);
  if (pipe == NULL) {
    return 0;
  }

  while (fgets(line, sizeof(line), pipe) != NULL) {
    size_t len = strlen(line);
    if (len > 0 && line[len - 1] == '\n') {
      line[len - 1] = '\0';
    }
    if (strlen(line) >= 4 && line[2] == ' ') {
      apply_git_status(list, line + 3, parse_git_status(line[0], line[1]));
    }
  }

  exit_status = pclose(pipe);
  return exit_status != -1 && WIFEXITED(exit_status) && WEXITSTATUS(exit_status) == 0;
}

static void free_entries(EntryList *list) {
  for (size_t i = 0; i < list->len; i++) {
    free(list->items[i].name);
    free(list->items[i].link_target);
  }
  free(list->items);
}

static int compare_entries(const void *left, const void *right) {
  const Entry *a = left;
  const Entry *b = right;
  int result = 0;

  switch (sort_mode) {
  case SORT_TYPE:
    result = type_rank(a->type) - type_rank(b->type);
    break;
  case SORT_NAME:
    result = strcmp(a->name, b->name);
    break;
  case SORT_SIZE: {
    off_t a_size = a->type == ENTRY_DIR && a->dir_size_known ? a->dir_size : a->size;
    off_t b_size = b->type == ENTRY_DIR && b->dir_size_known ? b->dir_size : b->size;
    result = (a_size > b_size) - (a_size < b_size);
    break;
  }
  case SORT_MODIFIED:
    result = (a->modified > b->modified) - (a->modified < b->modified);
    break;
  }

  if (result == 0 && sort_mode != SORT_NAME) {
    result = strcmp(a->name, b->name);
  }
  return reverse_sort ? -result : result;
}

static int parse_sort_mode(const char *value, SortMode *mode) {
  if (strcmp(value, "type") == 0) {
    *mode = SORT_TYPE;
  } else if (strcmp(value, "name") == 0) {
    *mode = SORT_NAME;
  } else if (strcmp(value, "size") == 0) {
    *mode = SORT_SIZE;
  } else if (strcmp(value, "modified") == 0 || strcmp(value, "time") == 0) {
    *mode = SORT_MODIFIED;
  } else {
    return 0;
  }
  return 1;
}

static void print_entries(const char *target_dir, EntryList *list, int show_git,
                          int long_mode) {
  size_t type_width = strlen("type");
  size_t perms_width = strlen("perms");
  size_t size_width = strlen("size");
  size_t modified_width = strlen("modified");
  size_t git_width = strlen("git");
  size_t name_width = strlen("name");
  size_t term_width = terminal_width();
  int use_color = should_use_color();
  char size_buffer[32];
  char perms_buffer[16];
  char modified_buffer[32];
  char name_buffer[1024];

  for (size_t i = 0; i < list->len; i++) {
    size_t type_len = strlen(list->items[i].kind);
    size_t name_len =
        list->items[i].name_len + (name_suffix(list->items[i].type) ? 1 : 0);

    if (list->items[i].link_target != NULL) {
      name_len += strlen(list->items[i].link_target) + 4;
    }

    if (list->items[i].type == ENTRY_DIR) {
      format_dir_size(&list->items[i], size_buffer, sizeof(size_buffer));
    } else {
      format_size(list->items[i].size, size_buffer, sizeof(size_buffer));
    }

    if (type_len > type_width) {
      type_width = type_len;
    }
    if (strlen(size_buffer) > size_width) {
      size_width = strlen(size_buffer);
    }
    if (long_mode) {
      format_permissions(list->items[i].mode, perms_buffer, sizeof(perms_buffer));
      format_modified_time(list->items[i].modified, modified_buffer,
                           sizeof(modified_buffer));
      if (strlen(perms_buffer) > perms_width) {
        perms_width = strlen(perms_buffer);
      }
      if (strlen(modified_buffer) > modified_width) {
        modified_width = strlen(modified_buffer);
      }
    }
    if (show_git && strlen(git_status_label(list->items[i].git_status)) > git_width) {
      git_width = strlen(git_status_label(list->items[i].git_status));
    }
    if (name_len > name_width) {
      name_width = name_len;
    }
  }

  if (term_width > 0) {
    size_t prefix_width = 2 + 2 + type_width + 2 + size_width + 2;
    if (long_mode) {
      prefix_width += perms_width + 2 + modified_width + 2;
    }
    if (show_git) {
      prefix_width += git_width + 2;
    }
    if (prefix_width + name_width > term_width) {
      name_width = term_width > prefix_width ? term_width - prefix_width : 8;
    }
  }

  printf("%s%s%s\n", use_color ? "\033[1m" : "", target_dir, color_reset(use_color));
  printf("%-2s  %-*s", "", (int)type_width, "type");
  if (long_mode) {
    printf("  %-*s", (int)perms_width, "perms");
  }
  printf("  %*s", (int)size_width, "size");
  if (long_mode) {
    printf("  %-*s", (int)modified_width, "modified");
  }
  if (show_git) {
    printf("  %-*s", (int)git_width, "git");
  }
  printf("  %-*s\n", (int)name_width, "name");

  for (size_t i = 0; i < list->len; i++) {
    if (list->items[i].type == ENTRY_DIR) {
      format_dir_size(&list->items[i], size_buffer, sizeof(size_buffer));
    } else {
      format_size(list->items[i].size, size_buffer, sizeof(size_buffer));
    }

    format_display_name(&list->items[i], name_buffer, sizeof(name_buffer), name_width);

    printf("%-2s  %s%-*s%s", entry_icon(&list->items[i]),
           entry_color(list->items[i].type, use_color), (int)type_width,
           list->items[i].kind, color_reset(use_color));
    if (long_mode) {
      format_permissions(list->items[i].mode, perms_buffer, sizeof(perms_buffer));
      printf("  %-*s", (int)perms_width, perms_buffer);
    }
    printf("  %*s", (int)size_width, size_buffer);
    if (long_mode) {
      format_modified_time(list->items[i].modified, modified_buffer,
                           sizeof(modified_buffer));
      printf("  %-*s", (int)modified_width, modified_buffer);
    }
    if (show_git) {
      printf("  %s%-*s%s", git_color(list->items[i].git_status, use_color),
             (int)git_width, git_status_label(list->items[i].git_status),
             color_reset(use_color));
    }
    printf("  %s%s%s", entry_color(list->items[i].type, use_color), name_buffer,
           color_reset(use_color));
    putchar('\n');
  }
}

static void print_json_string(const char *value) {
  putchar('"');
  for (const unsigned char *cursor = (const unsigned char *)value; *cursor; cursor++) {
    switch (*cursor) {
    case '"':
      printf("\\\"");
      break;
    case '\\':
      printf("\\\\");
      break;
    case '\b':
      printf("\\b");
      break;
    case '\f':
      printf("\\f");
      break;
    case '\n':
      printf("\\n");
      break;
    case '\r':
      printf("\\r");
      break;
    case '\t':
      printf("\\t");
      break;
    default:
      if (*cursor < 0x20) {
        printf("\\u%04x", *cursor);
      } else {
        putchar(*cursor);
      }
      break;
    }
  }
  putchar('"');
}

static void print_json_entries(const char *target_dir, EntryList *list, int show_git) {
  printf("{\n  \"path\": ");
  print_json_string(target_dir);
  printf(",\n  \"git\": %s,\n  \"entries\": [\n", show_git ? "true" : "false");

  for (size_t i = 0; i < list->len; i++) {
    char suffix = name_suffix(list->items[i].type);

    printf("    {\"type\": ");
    print_json_string(type_label(list->items[i].type));
    printf(", \"kind\": ");
    print_json_string(list->items[i].kind);
    printf(", \"name\": ");
    print_json_string(list->items[i].name);
    if (list->items[i].link_target != NULL) {
      printf(", \"link_target\": ");
      print_json_string(list->items[i].link_target);
    }
    printf(", \"size\": %jd", (intmax_t)list->items[i].size);
    if (list->items[i].type == ENTRY_DIR) {
      printf(", \"dir_size\": ");
      if (list->items[i].dir_size_known) {
        printf("%jd", (intmax_t)list->items[i].dir_size);
      } else {
        printf("null");
      }
      printf(", \"dir_items\": %zu, \"dir_readable\": %s", list->items[i].dir_items,
             list->items[i].dir_readable ? "true" : "false");
    }
    printf(", \"suffix\": ");
    if (suffix) {
      char suffix_string[] = {suffix, '\0'};
      print_json_string(suffix_string);
    } else {
      printf("null");
    }
    printf(", \"git\": ");
    if (show_git) {
      print_json_string(git_status_json(list->items[i].git_status));
    } else {
      printf("null");
    }
    printf("}%s\n", i + 1 == list->len ? "" : ",");
  }

  printf("  ]\n}\n");
}

void print_usage(const char *prog_name) {
  printf("Usage: %s [options] [directory]\n", prog_name);
  printf("Options:\n");
  printf("  -a, --all      Do not ignore entries starting with .\n");
  printf("      --json     Output entries as JSON\n");
  printf("  -l, --long     Show permissions and modified time\n");
  printf("      --sort     Sort by type, name, size, or modified\n");
  printf("  -r, --reverse  Reverse the sort order\n");
  printf("  -h, --help     Show this help message\n");
  printf("  -v, --version  Output version information\n");
}

int main(int argc, char *argv[]) {
  int opt;
  int show_all = 0;
  int output_json = 0;
  int long_mode = 0;

  static struct option long_options[] = {
      {"all", no_argument, 0, 'a'},     {"json", no_argument, 0, 'j'},
      {"long", no_argument, 0, 'l'},    {"sort", required_argument, 0, 's'},
      {"reverse", no_argument, 0, 'r'}, {"help", no_argument, 0, 'h'},
      {"version", no_argument, 0, 'v'}, {0, 0, 0, 0}};

  while ((opt = getopt_long(argc, argv, "alrhv", long_options, NULL)) != -1) {
    switch (opt) {
    case 'a':
      show_all = 1;
      break;
    case 'j':
      output_json = 1;
      break;
    case 'l':
      long_mode = 1;
      break;
    case 's':
      if (!parse_sort_mode(optarg, &sort_mode)) {
        fprintf(stderr, "invalid sort mode: %s\n", optarg);
        return 1;
      }
      break;
    case 'r':
      reverse_sort = 1;
      break;
    case 'h':
      print_usage(argv[0]);
      return 0;
    case 'v':
      printf("%s version %s\n", argv[0], VERSION);
      return 0;
    case '?':
      return 1;
    default:
      return 1;
    }
  }

  const char *target_dir = ".";
  if (optind < argc) {
    target_dir = argv[optind];
  }

  DIR *dir = opendir(target_dir);
  if (dir == NULL) {
    perror("opendir");
    return 1;
  }

  struct dirent *entry;
  struct stat st;
  char filepath[1024];
  EntryList entries = {0};
  int show_git;

  while ((entry = readdir(dir)) != NULL) {
    if (!show_all && entry->d_name[0] == '.') {
      continue;
    }

    snprintf(filepath, sizeof(filepath), "%s/%s", target_dir, entry->d_name);

    if (lstat(filepath, &st) == -1) {
      perror("lstat");
      continue;
    }

    if (S_ISLNK(st.st_mode)) {
      char *link_target = read_link_target(filepath);
      if (add_entry(&entries, entry->d_name, &st, ENTRY_LINK, 0, 0, 0, 0,
                    link_target) == -1) {
        free(link_target);
        perror("malloc");
        free_entries(&entries);
        closedir(dir);
        return 1;
      }
      free(link_target);
    } else if (S_ISREG(st.st_mode)) {
      EntryType type = (st.st_mode & 0111) ? ENTRY_EXE : ENTRY_FILE;
      if (add_entry(&entries, entry->d_name, &st, type, 0, 0, 0, 0, NULL) == -1) {
        perror("malloc");
        free_entries(&entries);
        closedir(dir);
        return 1;
      }
    } else if (S_ISDIR(st.st_mode)) {
      if (add_entry(&entries, entry->d_name, &st, ENTRY_DIR, 0, 0, 0, 0, NULL) == -1) {
        perror("malloc");
        free_entries(&entries);
        closedir(dir);
        return 1;
      }
    } else {
      if (add_entry(&entries, entry->d_name, &st, ENTRY_OTHER, 0, 0, 0, 0, NULL) ==
          -1) {
        perror("malloc");
        free_entries(&entries);
        closedir(dir);
        return 1;
      }
    }
  }

  closedir(dir);
  collect_dir_stats_parallel(target_dir, &entries, show_all);
  show_git = load_git_statuses(target_dir, &entries);
  qsort(entries.items, entries.len, sizeof(*entries.items), compare_entries);
  if (output_json) {
    print_json_entries(target_dir, &entries, show_git);
  } else {
    print_entries(target_dir, &entries, show_git, long_mode);
  }
  free_entries(&entries);
  return 0;
}
