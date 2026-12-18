#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <readline/readline.h>
#include <readline/history.h>
#include <dirent.h>
#include <limits.h>

#define INPUT_SIZE 2048
#define MAX_ARGS 64
#define MAX_ARG_LEN 128
#define MAX_PIPE_LIMIT 32
#define MAX_JOBS_LIMIT 64
#define MAX_COMPLETE_REGISTRY_LIMIT 64

#define max(a, b) ({ \
    __typeof__(a) _a = (a); \
    __typeof__(b) _b = (b); \
    _a > _b ? _a : _b; \
})

typedef enum {
  BUILTIN_ECHO,
  BUILTIN_EXIT,
  BUILTIN_TYPE,
  BUILTIN_PWD,
  BUILTIN_CD,
  BUILTIN_HISTORY,
  BUILTIN_JOBS,
  BUILTIN_COMPLETE,
  BUILTIN_UNKNOWN
} Builtin;

typedef enum {
  TOKEN_WORD,
  TOKEN_STDOUT_REDIRECT,
  TOKEN_STDERR_REDIRECT,
  TOKEN_STDOUT_APPEND,
  TOKEN_STDERR_APPEND,
  TOKEN_PIPE,
  TOKEN_BACKGROUND
} TokenType;

typedef struct {
  TokenType type;
  char *text;
} Token;

enum redirection_mode{
  REDIRECT_UNDEFINE,
  REDIRECT_OVERWRITE,
  REDIRECT_APPEND
};

typedef struct {
  int argc;
  enum redirection_mode stdout_mode;
  enum redirection_mode stderr_mode;
  char *stdout_output_file;
  char *stderr_output_file;
  char *argv[MAX_ARGS + 1];
} ParsedCommand;

typedef struct {
  size_t command_start;
  size_t command_count;
  int background;
} ParsedPipeline;

typedef struct {
  pid_t pgid;
  pid_t pids[MAX_PIPE_LIMIT];
  int pid_count;
} Launch;

enum JobState {
  JOB_RUNNING,
  JOB_STOPPED,
  JOB_DONE
};

typedef struct {
  int job_id;
  int pid_count;
  int live_count;
  int notified;
  pid_t pgid;
  pid_t pids[MAX_PIPE_LIMIT];
  enum JobState state;
  char *command;
} Job;

typedef struct {
  int count;
  int next_job_id;
  Job jobs[MAX_JOBS_LIMIT];
} JobList;

enum CompleteOptions {
  COMPLETE_COMMAND,
  COMPLETE_REMOVE,
  COMPLETE_PRINT,
};

typedef struct {
  char *command;
  enum CompleteOptions optoin;
  char *path;
} CompleteRegistry;

typedef struct {
  int count;
  CompleteRegistry registries[MAX_COMPLETE_REGISTRY_LIMIT];
} CompleteRegistryList;

enum HistoryAction {
  HISTORY_DISPLAY,
  HISTORY_CLEAR,
  HISTORY_WRITE,
  HISTORY_READ,
  HISTORY_APPEND
};

static const char *builtin_commands[] = {
  "cd",
  "pwd",
  "echo",
  "exit",
  "type",
  "history",
  "jobs",
  "complete",
  NULL
};

Builtin type_command(const char *cmd);
char* get_history_env();
static void free_tokens(Token tokens[], size_t token_count);
static int emit_token(Token tokens[], size_t capacity, size_t *count, TokenType type, const char *text);
static int append_character(char buffer[], size_t *length, char c);
int tokenize(const char *input, Token tokens[], size_t capacity);
void initialize_command(ParsedCommand *command);
static int dispatch_pipeline(ParsedCommand commands[], const ParsedPipeline *pipeline, int *history_pending_counterm, JobList *jobs_list, CompleteRegistryList *complete_reg_list);
char *join_command_text(ParsedCommand commands[], size_t count);
void report_added_job(int job_id, pid_t pgid);
int add_job (Launch *pid_list, JobList *jobs_list, char* command);
int reap_job(JobList *jobs_list);
void update_job_states(JobList *jobs_list); 
void remove_job_at(JobList *jobs_list, int index);
void remove_done_jobs(JobList *jobs_list);
void report_done_jobs(JobList *jobs_list);
static int restore_standard_fds(int saved[3]);
int parse_token(const Token tokens[], size_t token_count, ParsedCommand commands[], size_t command_capacity, ParsedPipeline piplines[], size_t pipeline_capacity);
int execute_command(ParsedCommand command, int *history_pending_counter, int in_child, JobList *jobs_list, CompleteRegistryList *complete_reg_list);
static int is_first_command(int start);
char **shell_completion(const char *input, int start, int end);
char* dir_discovery();
static void free_commands(char **items, size_t count);
static int add_commands(char ***items, size_t *count, size_t *capacity, const char *name);
char *command_generator(const char *input, int state);
void echo_builtin(int argc, char *argv[]);
void type_builtin(const char *cmd);
void pwd_builtin();
void cd_builtin(const char *path);
void jobs_builtin(JobList *jobs_list);
int add_commplete_registory(CompleteRegistryList *complete_reg_list, enum CompleteOptions option, char *reg_command, char *reg_path);
void remove_commplete_registory(CompleteRegistryList *complete_reg_list, char *reg_command);
void print_commplete_registory(CompleteRegistryList *complete_reg_list, char *reg_command);
void complete_builtin(CompleteRegistryList *complete_reg_list, enum CompleteOptions option, char *reg_command, char *reg_path);
char *get_job_state(enum JobState job_state);
void history_builtin(enum HistoryAction action, int num_of_entries, const char *history_file, int *history_pending_counter);
char* search_path(const char *full_path);
void print_command_location(const char *cmd);
int run_program(char *argv[]);
void exec_external(char *argv[]);
int std_redirection(enum redirection_mode stdout_redirect_mode, 
                    enum redirection_mode stderr_redirect_mode, 
                    const char *stdout_output_file, 
                    const char *stderr_output_file);
int launch_pipeline(ParsedCommand commands[], size_t command_capacity, int *history_pending_counter, Launch *pid_list, JobList *jobs_list, CompleteRegistryList *complete_reg_list);
int wait_pipeline(Launch *pid_list);

int main(void) {
  char *history_env_path = NULL;
  int history_pending_counter = 0;
  int stop_shell = 0;

  setbuf(stdout, NULL);

  rl_attempted_completion_function = shell_completion;
  using_history();

  history_env_path = get_history_env();
  if (history_env_path != NULL) {
    read_history(history_env_path);
  }

  JobList jobs_list = (JobList) {
    .count = 0,
    .next_job_id = 1
  };

  CompleteRegistryList complete_reg_list;
  complete_reg_list.count = 0;
  
  while (!stop_shell) {
    if (reap_job(&jobs_list) == -1) {
      fprintf(stderr, "jobs: faile to reap job\n");
      break;
    }
    char *input = readline("$ ");

    if (input == NULL) {
      break;
    }

    if (input[0] == '\0') {
      free(input);
      continue;
    }

    add_history(input);
    history_pending_counter++;

    Token tokens[INPUT_SIZE];

    int token_count = tokenize(input, tokens, sizeof tokens / sizeof tokens[0]);

    if (token_count == -1) {
      free(input);
      continue;
    }

    if (token_count == 0) {
      free(input);
      continue;
    }

    ParsedCommand *commands = calloc((size_t)token_count, sizeof *commands);

    ParsedPipeline *pipelines = calloc((size_t)token_count, sizeof *pipelines);

    if (commands == NULL || pipelines == NULL) {
      perror("calloc");
      free(commands);
      free(pipelines);
      free_tokens(tokens, (size_t)token_count);
      free(input);
      break;
    }

    int pipeline_count = parse_token(tokens, (size_t)token_count, commands, (size_t)token_count, pipelines, (size_t)token_count);

    if (pipeline_count >= 0) {
      for (int p = 0; p < pipeline_count; p++) {
        int saved[3] = {-1, -1, -1};
        int save_failed = 0;

        for (int fd = 0; fd < 3; fd++) {
          saved[fd] = dup(fd);

          if (saved[fd] == -1) {
            perror("dup");
            save_failed = 1;
            break;
          }
        }

        if (save_failed) {
          for (int fd = 0; fd < 3; fd++) {
            if (saved[fd] != -1) {
              close(saved[fd]);
            }
          }

          stop_shell = 1;
          break;
        }

        int executed_state = dispatch_pipeline(commands, &pipelines[p], &history_pending_counter, &jobs_list, &complete_reg_list);
        fflush(NULL);

        if (restore_standard_fds(saved) == -1) {
          stop_shell = 1;
          break;
        }

        if (executed_state == 1) {
          stop_shell = 1;
          break;
        }
      }
    }
    free(commands);
    free(pipelines);
    free_tokens(tokens, (size_t)token_count);
    free(input);

  }

  if (history_env_path != NULL) {
    int error = write_history(history_env_path);

    if (error != 0) {
      fprintf(stderr, "history: cannot save %s: %s\n", history_env_path, strerror(error));
    }
  }

  free(history_env_path);
  return 0;
  
}

char* get_history_env() {
  const char *history_env_path;
  history_env_path = getenv("HISTFILE");

  if (history_env_path == NULL || history_env_path[0] == '\0') {
    return NULL;
  }
  return strdup(history_env_path);
}


static void free_tokens(Token tokens[], size_t token_count) {
  for (size_t i = 0; i < token_count; i++){
    free(tokens[i].text);
    tokens[i].text = NULL;
  }
}

static int emit_token(Token tokens[], size_t capacity, size_t *count, TokenType type, const char *text) {
  if (*count >= capacity) {
    fprintf(stderr, "tokenize: too many tokens\n");
    return -1;
  }

  char *copy = NULL;

  if(text != NULL) {
    copy = strdup(text);

    if (copy == NULL) {
      perror("strdup");
      return -1;
    }
  }

  tokens[*count].type = type;
  tokens[*count].text = copy;
  (*count)++;

  return 0;
}

static int append_character(char buffer[], size_t *length, char c) {
  if (*length >= MAX_ARG_LEN - 1) {
    fprintf(stderr, "tokenize: argument too long\n");
    return -1;
  }
  
  buffer[(*length)++] = c;
  return 0;
}

int tokenize (const char *input, Token tokens[], size_t capacity) {
  size_t count = 0;
  size_t length = 0;

  int started = 0;
  int protected_word = 0;

  char quote = '\0';
  char word[MAX_ARG_LEN];

  for (size_t i = 0; ; i++) {
    char c = input[i];

    if (c == '\0') {
      if (quote != '\0') {
        fprintf(stderr, "syntax error: unclosed quote\n");
        goto fail;
      }

      if (started) {
        word[length] = '\0';

        if(emit_token(tokens, capacity, &count, TOKEN_WORD, word) == -1) {
          goto fail;
        }
      }

      return (int)count;
    }

    if (quote == '\'') {
      if ( c == '\'') {
        quote = '\0';
      }
      else if (append_character(word, &length, c) == -1) {
        goto fail;
      }

      continue;
    }

    if (c == '\\') {
      char next = input[i + 1];

      if (next == '\0') {
        fprintf(stderr, "syntax error: trailing backslash\n");
        goto fail;
      }

      protected_word = 1;

      if (quote == '"') {
        if (next == '"' || next == '\\' || next == '$' || next =='`') {
          if (append_character(word, &length, next) == -1 ) {
            goto fail;
          }

          started = 1;
          i++;
        } 
        else if (next == '\n') {
          i++;
        }
        else {
          if (append_character(word, &length, '\\') == -1) {
            goto fail;
          }

          started = 1;
        }
      }
      else {
        if (next != '\n') {
          if (append_character(word, &length, next) == -1) {
            goto fail;
          }

          started = 1;
        }

        i++;
      }
      
      continue;
    }

    if (quote == '"') {
      if (c == '"') {
        quote = '\0';
      } else if (append_character(word, &length, c) == -1) {
        goto fail;
      }

      continue;
    }

    if (c == '\'' || c == '"') {
      quote = c;
      started = 1;
      protected_word = 1;
      continue;
    }

    if (c == ' ' || c == '\t' || c == '\n') {
      if (started) {
        word[length] = '\0';

        if (emit_token(tokens, capacity, &count, TOKEN_WORD, word) == -1) {
            goto fail;
        }
      }

      length = 0;
      started = 0;
      protected_word = 0;
      continue;
    }

    if (c == '>' || c == '|' || c == '&') {
      TokenType type;
      int stderr_redirect = 0;

      if((c == '&' && input[i + 1] == '&') || 
         (c == '|' && input[i + 1] == '|') ||
         (c == '|' && input[i + 1] == '&')) {
          fprintf(stderr, "syntax error: operator '%c%c' is not supported yet\n", c, input[i + 1]);
          goto fail;
      }

      if (c == '>' && !protected_word && length == 1 && (word[0] == '1' || word[0] == '2')) {
        stderr_redirect = (word[0] == '2');
        length = 0;
        started = 0;
      }

      if (started) {
        word[length] = '\0';

        if (emit_token(tokens, capacity, &count, TOKEN_WORD, word) == -1) {
          goto fail;
        }
      }

      length = 0;
      started = 0;
      protected_word = 0;

      if (c == '>') {
        int append = (input[i + 1] == '>');

        if (stderr_redirect) {
          type = append ? TOKEN_STDERR_APPEND : TOKEN_STDERR_REDIRECT;
        }
        else {
          type = append ? TOKEN_STDOUT_APPEND : TOKEN_STDOUT_REDIRECT;
        }

        if (append) {
          i++;
        }
      }
      else {
        type = (c == '|') ? TOKEN_PIPE : TOKEN_BACKGROUND;
      }

      if (emit_token(tokens, capacity, &count, type, NULL) == -1) {
        goto fail;
      }

      continue;
    }

    if (append_character(word, &length, c) == -1) {
      goto fail;
    }

    started = 1;

  }

fail:
  free_tokens(tokens, count);
  return -1;
}

void initialize_command(ParsedCommand *command) {
  command->argc = 0;
  command->argv[0] = NULL;
  command->stdout_mode = REDIRECT_UNDEFINE;
  command->stderr_mode = REDIRECT_UNDEFINE;
  command->stdout_output_file = NULL;
  command->stderr_output_file = NULL;
}

int parse_token(const Token tokens[], size_t token_count, ParsedCommand commands[], size_t command_capacity, ParsedPipeline pipelines[], size_t pipeline_capacity) {
  if (token_count == 0) {
    return 0;
  }

  if (command_capacity == 0 || pipeline_capacity == 0) {
    fprintf(stderr, "parse: out of capacity\n");
    return -1;
  }

  size_t current = 0;
  size_t pipeline_start = 0;
  size_t pipeline_count = 0;

  int expecting_file = 0;

  initialize_command(&commands[current]);

  for (size_t i = 0; i < token_count; i++) {
    const Token *token = &tokens[i];
    ParsedCommand *command = &commands[current];

    if (token->type == TOKEN_WORD) {
      if (token->text == NULL) {
        fprintf(stderr, "syntax error: invalid word\n");
        return -1;
      }

      if(expecting_file == 1) {
        command->stdout_output_file = token->text;
        expecting_file = 0;
      }
      else if (expecting_file == 2) {
        command->stderr_output_file = token->text;
        expecting_file = 0;
      }
      else {
        if (command->argc >= MAX_ARGS) {
          fprintf(stderr, "parse: too many arguments\n");
          return -1;
        }

        command->argv[command->argc++] = token->text;
        command->argv[command->argc] = NULL;
      }

      continue;
    }

    if (expecting_file != 0) {
      fprintf(stderr, "syntx error: expected redirection filename\n");
      return -1;
    }

    switch(token->type) {
      case TOKEN_STDOUT_REDIRECT:
      case TOKEN_STDOUT_APPEND:
        command->stdout_mode = token->type == TOKEN_STDOUT_APPEND ? REDIRECT_APPEND : REDIRECT_OVERWRITE;
        expecting_file = 1;
        break;
      
      case TOKEN_STDERR_REDIRECT:
      case TOKEN_STDERR_APPEND:
        command->stdout_mode = token->type == TOKEN_STDERR_APPEND ? REDIRECT_APPEND : REDIRECT_OVERWRITE;
        expecting_file = 2;
        break;

      case TOKEN_PIPE:
        if (command->argc == 0) {
          fprintf(stderr, "syntax error: expected command before '|'\n");
          return -1;
        }

        if (current - pipeline_start + 1 >= MAX_PIPE_LIMIT) {
          fprintf(stderr, "maximum pipeline command limit exceeded\n");
          return -1;
        }

        if (current + 1 >= command_capacity) {
          fprintf(stderr, "parse: command capacity exceeded\n");
          return -1;
        }

        current++;
        initialize_command(&commands[current]);
        break;
      
      case TOKEN_BACKGROUND:
        if (command->argc == 0) {
          fprintf(stderr, "syntax error: expected command before '&'\n");
          return -1;
        }

        if (pipeline_count >= pipeline_capacity) {
          fprintf(stderr, "parse: pipeline capacity exceeded\n");
          return -1;
        }

        pipelines[pipeline_count++] = (ParsedPipeline) {
          .command_start = pipeline_start,
          .command_count = current - pipeline_start + 1,
          .background = 1
        };

        if (i + 1 == token_count) {
          return (int)pipeline_count;
        }

        if (current + 1 >= command_capacity) {
          fprintf(stderr, "parse: command capacity exceeded\n");
          return -1;
        }

        current++;
        pipeline_start = current;
        initialize_command(&commands[current]);
        break;
      default:
          fprintf(stderr, "syntax error: unexpected token\n");
          return -1;
    }

  }

  if (expecting_file != 0) {
    fprintf(stderr, "syntax error: expected redirection filename\n");
    return -1;
  }

  if (commands[current].argc == 0) {
    fprintf(stderr, "parse: pipeline capacity exceeded\n");
    return -1;
  }

  if (pipeline_count >= pipeline_capacity) {
    fprintf(stderr, "parse: pipeline capcity exceeded\n");
    return -1;
  }

  pipelines[pipeline_count++] = (ParsedPipeline) {
    .command_start = pipeline_start,
    .command_count = current - pipeline_start + 1,
    .background = 0
  };

  return (int)pipeline_count;

}

static int dispatch_pipeline(ParsedCommand commands[], const ParsedPipeline *pipeline, int *history_pending_counter, JobList *jobs_list, CompleteRegistryList *complete_reg_list) {
  ParsedCommand *first = &commands[pipeline->command_start];

  if (pipeline->background) {
    Launch launcher;
    char *command_text = join_command_text(first, pipeline->command_count);
    if(command_text == NULL) {
      return -1;
    }
    if (launch_pipeline(first, pipeline->command_count, history_pending_counter, &launcher, jobs_list, complete_reg_list) == -1) {
      free(command_text);
      return -1;
    }
    if (add_job(&launcher, jobs_list, command_text) == -1) {
      free(command_text);
      return -1;
    }
    return 0;
  }

  if (pipeline->command_count > 1) {
    Launch launcher;
    launch_pipeline(first, pipeline->command_count, history_pending_counter, &launcher, jobs_list, complete_reg_list);
    return wait_pipeline(&launcher);
  }

  return execute_command(first[0], history_pending_counter, 0, jobs_list, complete_reg_list); 
}

char *join_command_text(ParsedCommand commands[], size_t cmd_count) {
  size_t capacity = 1;
  for (size_t i = 0; i < cmd_count; i++) {
    for (char **arg_ptr = commands[i].argv; *arg_ptr; arg_ptr++ ) {
      capacity += strlen(*arg_ptr) + 1;
    }
    capacity += 3;
  }

  char* command_text = malloc(capacity);
  if(!command_text) {
    return NULL;
  }

  command_text[0] = '\0';
  for (size_t i = 0; i < cmd_count; i++) {
    if (i > 0) {
      command_text = strcat(command_text, "| ");
    }
    for (char **arg_ptr = commands[i].argv; *arg_ptr; arg_ptr++) {
      command_text = strcat(command_text, *arg_ptr);
      command_text = strcat(command_text, " ");
    }
  }
  return command_text;
}

int add_job (Launch *pid_list, JobList *jobs_list, char *command) {

  if (jobs_list->count == MAX_JOBS_LIMIT) {
    fprintf(stderr, "add_job: Exceed jobs limit\n");
    return -1;
  }

  if(jobs_list->count == 0) {
    jobs_list->next_job_id = 1;
  }

  Job newJob = (Job) {
    .job_id = jobs_list->next_job_id,
    .pid_count = pid_list->pid_count,
    .live_count = pid_list->pid_count,
    .notified = 0,
    .pgid = pid_list->pgid,
    .state = JOB_RUNNING,
  };

  newJob.command = command;

  for(size_t i = 0; i < (size_t)pid_list->pid_count; i++) {
    newJob.pids[i] = pid_list->pids[i];
  }

  jobs_list->jobs[jobs_list->count] = newJob;
  jobs_list->count++;
  jobs_list->next_job_id++;

  report_added_job(newJob.job_id, newJob.pgid);
   
  return 0;
}

void report_added_job(int job_id, pid_t pgid) {
  printf("[%d] %d\n", job_id, pgid);
}

int reap_job (JobList *jobs_list) {
  update_job_states(jobs_list);
  report_done_jobs(jobs_list);

  return 0;
}

void update_job_states(JobList *jobs_list) {
  pid_t pid;
  int status;

  while((pid = waitpid(-1, &status, WNOHANG)) > 0) {
    for (int i = 0; i < jobs_list->count; i ++) {
      Job *job = &jobs_list->jobs[i];
      for (int j = 0; j < job->pid_count; j++) {
        if( pid == job->pids[j]) {
          job->pids[j] = 0;
          job->live_count--;
          if (job->live_count == 0) job->state = JOB_DONE;
          goto next_child;
        }
      }
    }
  }
  next_child:;
}

void remove_job_at(JobList *jobs_list, int index) {
  free(jobs_list->jobs[index].command);
  memmove(&jobs_list->jobs[index], &jobs_list->jobs[index+1], (jobs_list->count - index - 1) * sizeof(Job));
  jobs_list->count--;
  if (jobs_list->count == index) {
    jobs_list->next_job_id--;
  }
}

void remove_done_jobs(JobList *jobs_list) {
  for (int i = 0; i < jobs_list->count; i++) {
    if (jobs_list->jobs[i].state == JOB_DONE) {
      remove_job_at(jobs_list, i);
    }
  }
}

void report_done_jobs(JobList *jobs_list) {
  for (int i = 0; i < jobs_list->count; i++) {
    if (jobs_list->jobs[i].state == JOB_DONE) {
      char mark = (i == jobs_list->count - 1) ? '+' : (i == jobs_list->count - 2) ? '-' : ' ';
      printf("[%d]%c  Done                 %s\n", jobs_list->jobs[i].job_id, mark, jobs_list->jobs[i].command);
      remove_job_at(jobs_list, i);
    }
  }
}

static int restore_standard_fds(int saved[3]) {
  int result = 0;

  for (int fd = 0; fd < 3; fd++) {
    if (saved[fd] == -1) {
      continue;
    }

    int restored;

    do {
      restored = dup2(saved[fd], fd);
    } while (restored == -1 && errno == EINTR);

    if (restored == -1) {
      perror("dup2 restore");
      result = -1;
    }

    close(saved[fd]);
    saved[fd] = -1;
  }

  return result;
}


int execute_command(ParsedCommand command, int *history_pending_counter, int in_child, JobList *jobs_list, CompleteRegistryList *complete_reg_list) {
  if (command.stdout_output_file != NULL || command.stderr_output_file != NULL) {
    std_redirection(command.stdout_mode, command.stderr_mode, command.stdout_output_file, command.stderr_output_file);
  }

  if (strncmp(command.argv[0], "exit" , 4) == 0 && strlen(command.argv[0]) == 4) {
    return 1;
  }
  else if (strncmp(command.argv[0], "echo" , 4) == 0 && strlen(command.argv[0]) == 4) {
    echo_builtin(command.argc, command.argv);
  }
  else if (strncmp(command.argv[0], "type" , 4) == 0 && strlen(command.argv[0]) == 4) {
    if (command.argc != 1) {
      type_builtin(command.argv[1]);
    } 
  }
  else if (strncmp(command.argv[0], "jobs" , 4) == 0 && strlen(command.argv[0]) == 4) {
    jobs_builtin(jobs_list);
  }
  else if (strncmp(command.argv[0], "complete" , 8) == 0 && strlen(command.argv[0]) == 8) {
    enum CompleteOptions option;
    if (command.argc > 1) {
      if (strncmp(command.argv[1], "-C" , 2) == 0 && strlen(command.argv[1]) == 2) {
        if (command.argc == 4) {
          option = COMPLETE_COMMAND;
          complete_builtin(complete_reg_list, option, command.argv[3], command.argv[2]);
        }
        else {
          fprintf(stderr, "complete: -C: option requires an argument\n");
          return -1;
        }
      }
      else if (strncmp(command.argv[1], "-r" , 2) == 0 && strlen(command.argv[1]) == 2) {
        option = COMPLETE_REMOVE;
        if (command.argc == 2) {
          complete_builtin(complete_reg_list, option, NULL, NULL);
        }
        else {
          complete_builtin(complete_reg_list, option, command.argv[2], NULL);
        }
      }
      else if (strncmp(command.argv[1], "-p" , 2) == 0 && strlen(command.argv[1]) == 2) {
        option = COMPLETE_PRINT;
        if (command.argc == 2) {
          complete_builtin(complete_reg_list, option, NULL, NULL);
        }
        else {
          complete_builtin(complete_reg_list, option, command.argv[2], NULL);
        }
      }
      else {
        fprintf(stderr, "complete: unknown options\n");
        return -1;
      }
    }
    else {
      option = COMPLETE_PRINT;
      complete_builtin(complete_reg_list, option, command.argv[2], NULL);
    }
    
  }
  else if (strncmp(command.argv[0], "pwd", 3) == 0 && strlen(command.argv[0]) == 3) {
    pwd_builtin();
  }
  else if (strncmp(command.argv[0], "cd", 2) == 0 && strlen(command.argv[0]) == 2) {
    if (command.argc > 2) {
      fprintf(stderr, "cd: too many arguments\n");
      return -1;
    }
    else {
      cd_builtin(command.argv[1]);
    }
  }
  else if (strncmp(command.argv[0], "history", 7) == 0 && strlen(command.argv[0]) == 7) {
    enum HistoryAction action;
    int number_of_entries = 0;
    const char *history_file = NULL;
    if (command.argc == 2 && strncmp(command.argv[1], "-" , 1) != 0) {
      const char *arg = command.argv[1];
      char *endptr;

      errno = 0;
      long val = strtol(arg, &endptr, 10);

      if (endptr == arg || *endptr != '\0') {
        fprintf(stderr, "history: %s: numeric argument required\n", arg);
        return -1;
      }

      if (errno == ERANGE || val < 0 || val > INT_MAX) {
        fprintf(stderr, "history: %s: count must be between 0 and %d\n", arg, INT_MAX);
        return -1;
      }

      number_of_entries = (int)val;
      action = HISTORY_DISPLAY;
      history_builtin(action, number_of_entries, history_file, history_pending_counter);
    }
    else if (command.argc >= 2) {
      char *history_env_path = get_history_env();
      if (command.argc == 2 && history_env_path != NULL) {
        history_file = history_env_path;
      }
      if (strncmp(command.argv[1], "-" , 1) != 0) {
        fprintf(stderr, "history: too many arguments\n");
        return -1;
      }
      else if (strncmp(command.argv[1], "-c" , 2) == 0 && strlen(command.argv[1]) == 2) {
          action = HISTORY_CLEAR;
          history_builtin(action, number_of_entries, history_file, history_pending_counter);
      }
      else if (strncmp(command.argv[1], "-r" , 2) == 0 && strlen(command.argv[1]) == 2) {
        action = HISTORY_READ;
        history_file = command.argv[2];
        history_builtin(action, number_of_entries, history_file, history_pending_counter);
      }
      else if (strncmp(command.argv[1], "-w" , 2) == 0 && strlen(command.argv[1]) == 2) {
        action = HISTORY_WRITE;
        history_file = command.argv[2];
        history_builtin(action, number_of_entries, history_file, history_pending_counter);
      }
      else if (strncmp(command.argv[1], "-a" , 2) == 0 && strlen(command.argv[1]) == 2) {
        action = HISTORY_APPEND;
        history_file = command.argv[2];
        history_builtin(action, number_of_entries, history_file, history_pending_counter);
      }
      else {
        fprintf(stderr, "history: unknown options\n");
        return -1;
      }
      free(history_env_path);
    }
    else {
      action = HISTORY_DISPLAY;
      history_builtin(action, number_of_entries, history_file, history_pending_counter);
    }

  }
  else {
    if (in_child) {
      exec_external(command.argv);
    }
    else{
      run_program(command.argv);
    }
  }
  return 0;
}

int run_program(char *argv[]) {
  pid_t pid = fork();
  
  if (pid == -1) {
    perror("fork");
    return -1;
  }

  if (pid == 0) {
    exec_external(argv);
  }

  int status;

  if (waitpid(pid, &status, 0) == -1) {
    perror("waitpid");
    return -1;
  }

  return 0;
}

void exec_external(char *argv[]) {
  char *full_path = search_path(argv[0]);
  if (full_path == NULL) {
    fprintf(stderr, "%s: not found\n", argv[0]);
    _exit(EXIT_FAILURE);
  }

  if (execv(full_path, argv) == -1) {
    free(full_path);
    perror("execv failed");
    _exit(EXIT_FAILURE);
  }
  free(full_path);
  _exit(EXIT_SUCCESS);
}

static int is_first_command(int start) {
  for (int i = 0; i < start; i++) {
    if(!isspace((unsigned char)rl_line_buffer[i])) {
      return 0;
    }
  }
  return 1;
}

char **shell_completion(const char *input, int start, int end) {
  (void)end;
  char **matches;

  matches = (char **)NULL;

  if (start == 0 || is_first_command(start)) {
    matches = rl_completion_matches(input, command_generator);
    return (matches);
  }
  else {
    return rl_completion_matches(input, rl_filename_completion_function);
  }

  return NULL;
}

char* dir_discovery() {
  const char *path;
  path = getenv("PATH");
  
  if (path == NULL) {
    path = "/usr/bin:/bin";
  }

  return strdup(path);
}

static void free_commands(char **items, size_t count) {
  for(size_t i = 0; i < count; i++) {
    free(items[i]);
  }

  free(items);
}

static int add_commands(char ***items, size_t *count, size_t *capacity, const char *name) {
  for(size_t i = 0; i < *count; i++) {
    if(strcmp((*items)[i], name) == 0 ) {
      return 0;
    }
  }

  if(*count == *capacity){
    if(*capacity > SIZE_MAX / 2) {
      return -1;
    }
 
    size_t new_capacity = (*capacity ==0 ) ? 16 : *capacity * 2;

    if(new_capacity > SIZE_MAX / sizeof **items) {
      return -1;
    }

    char **new_items = realloc(*items, new_capacity * sizeof **items);

    if (new_items == NULL){
      return -1;
    }

    *items = new_items;
    *capacity = new_capacity;
  }

  char *copy = strdup(name);
  if(copy == NULL) {
    return -1;
  }

  (*items)[(*count)++] = copy;
  return 0;
}

char *command_generator(const char *input, int state) {
  static char **candidates = NULL;
  static size_t candidate_count = 0;
  static size_t candidate_capacity = 0;
  static size_t candidate_index = 0;
  
  if(state == 0) {
    char *env_path = NULL;
    DIR *current_dir = NULL;
    size_t input_len = strlen(input);

    free_commands(candidates, candidate_count);
    candidates = NULL;
    candidate_count = 0;
    candidate_capacity = 0;
    candidate_index = 0;

    for(size_t i = 0; builtin_commands[i] != NULL; i++) {
      const char *name = builtin_commands[i];

      if(strncmp(name, input, input_len) == 0) {
        if(add_commands(&candidates, &candidate_count, &candidate_capacity, name) == -1) {
          goto build_failed;
        }
      }
    }

    env_path = dir_discovery();
    if(env_path == NULL) {
      goto build_failed;
    }

    char *path_ptr = env_path;
    char *dir;

    while ((dir = strsep(&path_ptr, ":")) != NULL) {
      if(*dir == '\0') {
        dir = ".";
      }

      current_dir = opendir(dir);

      if(current_dir == NULL) {
        continue;
      }

      struct dirent *entry;

      while ((entry = readdir(current_dir)) != NULL) {
        const char *name = entry->d_name;

        if(strncmp(name, input, input_len) != 0) {
          continue;
        }

        size_t dir_len = strlen(dir);
        size_t name_len = strlen(name);

        if(dir_len > SIZE_MAX - name_len - 2){
          goto build_failed;
        }

        size_t path_size = dir_len + name_len + 2;
        char *full_path = malloc(path_size);

        if(full_path == NULL) {
          goto build_failed;
        }

        snprintf(full_path, path_size, "%s/%s", dir, name);

        struct stat file_stat;
        int is_executable = 
            stat(full_path, &file_stat) == 0 &&
            S_ISREG(file_stat.st_mode) &&
            access(full_path, X_OK) == 0;

        free(full_path);
        
        if(is_executable) {
          if (add_commands(&candidates,
                            &candidate_count,
                            &candidate_capacity,
                            name) == -1) {
            goto build_failed;
          }
        }
      }

    
      closedir(current_dir);
      current_dir = NULL;
    }

    free(env_path);
    goto build_complete;

build_failed:
    if (current_dir != NULL) {
      closedir(current_dir);
    }

    free(env_path);
    free_commands(candidates, candidate_count);

    candidates = NULL;
    candidate_count = 0;
    candidate_capacity = 0;
    candidate_index = 0;

    fprintf(stderr, "Failed to allocate completion candidates.\n");
    return NULL;

build_complete:
    ;
  }

  if(candidate_index < candidate_count) {
    char *match = strdup(candidates[candidate_index]);

    if(match != NULL) {
      candidate_index++;
      return match;
    }

    fprintf(stderr, "Falied to allocate completion match.\n");
  }

  free_commands(candidates, candidate_count);

  candidates = NULL;
  candidate_count = 0;
  candidate_capacity = 0;
  candidate_index = 0;

  return NULL;
}

Builtin type_command(const char *cmd) {
  if (strncmp(cmd, "echo", 4) == 0 && strlen(cmd) == 4) return BUILTIN_ECHO;
  if (strncmp(cmd, "exit", 4) == 0 && strlen(cmd) == 4) return BUILTIN_EXIT;
  if (strncmp(cmd, "type", 4) == 0 && strlen(cmd) == 4) return BUILTIN_TYPE;
  if (strncmp(cmd, "pwd", 3) == 0 && strlen(cmd) == 3) return BUILTIN_PWD;
  if (strncmp(cmd, "cd", 2) == 0 && strlen(cmd) == 2) return BUILTIN_CD;
  if (strncmp(cmd, "history", 7) == 0 && strlen(cmd) == 7) return BUILTIN_HISTORY;
  if (strncmp(cmd, "jobs", 4) == 0 && strlen(cmd) == 4) return BUILTIN_JOBS;
  if (strncmp(cmd, "complete", 8) == 0 && strlen(cmd) == 8) return BUILTIN_COMPLETE;
  return BUILTIN_UNKNOWN;
}

void echo_builtin(int argc, char *argv[]) {
  for (int i = 1; i < argc; i++){
    printf("%s", argv[i]);
    if (i < argc - 1) {
      printf(" ");
    }
  }
  printf("\n");
}

void type_builtin(const char *cmd) {
  switch (type_command(cmd)) {
    case BUILTIN_ECHO:
    case BUILTIN_EXIT:
    case BUILTIN_TYPE:
    case BUILTIN_PWD:
    case BUILTIN_CD:
    case BUILTIN_HISTORY:
    case BUILTIN_JOBS:
    case BUILTIN_COMPLETE:
      printf("%s is a shell builtin\n", cmd);
      break;
    case BUILTIN_UNKNOWN:
    default:
      print_command_location(cmd);
      break;
  }
}

void pwd_builtin() {
  char cwd[PATH_MAX];
  getcwd(cwd, sizeof(cwd));
  printf("%s\n", cwd);
}

void cd_builtin(const char *path) {
  int status;
  char *home_path, *cd_path;

  home_path = getenv("HOME");
  if (home_path == NULL) {
    home_path = "/";
  }

  if (path == NULL || (strcmp(path, "~") == 0)) {
    cd_path = strdup(home_path);
  }
  else if (strncmp(path, "~/", 2) == 0) {
    size_t home_size = strlen(home_path);
    size_t remain_size = strlen(path + 1);
    size_t total_size = home_size + remain_size + 1;

    cd_path = malloc(total_size);
    if (cd_path != NULL) {
      int length_needed = snprintf(cd_path, total_size, "%s%s", home_path, path + 1);

      if (length_needed < 0 || (size_t)length_needed >= total_size) {
        fprintf(stderr, "Buffer too small (or encoding error)\n");
      }
    }
  }
  else {
    cd_path = strdup(path);
  }

  if (cd_path == NULL) {
    fprintf(stderr, "Memory Allocation Failed\n");
    return;
  }
  
  status = chdir(cd_path);
  if (status == -1) {
    fprintf(stderr, "cd: %s: %s\n", path, strerror(errno));
    free(cd_path);
    return;
  }
  free(cd_path);
}

void jobs_builtin(JobList *jobs_list) {
  update_job_states(jobs_list);

  int job_count = jobs_list->count;
  for (int i = 0; i < job_count; i++) {
    Job *job = &jobs_list->jobs[i];
    char mark = (i == job_count - 1) ? '+' : (i == job_count - 2) ? '-' : ' ';
    printf("[%d]%c %-24s %s\n", job->job_id, mark,
          get_job_state(job->state), job->command);
  }
  remove_done_jobs(jobs_list);
}

int add_commplete_registory(CompleteRegistryList *complete_reg_list, enum CompleteOptions option, char *reg_command, char *reg_path) {
  if(complete_reg_list->count == MAX_COMPLETE_REGISTRY_LIMIT) {
    fprintf(stderr, "complete: Exceed complete registory limit\n");
    return -1;
  }

  CompleteRegistry newReg = (CompleteRegistry) {
    .command = reg_command,
    .optoin = COMPLETE_COMMAND,
    .path = reg_path,
  };

  complete_reg_list->count++;
  complete_reg_list->registries[complete_reg_list->count] = newReg;

  return 0;

}

void remove_commplete_registory(CompleteRegistryList *complete_reg_list, char *reg_command) {
  int i = 0;
  i += 1;
}

void print_commplete_registory(CompleteRegistryList *complete_reg_list, char *reg_command) {
  CompleteRegistry current_reg;
  if (reg_command == NULL) {
    if (complete_reg_list->count > 0) {
      for (int i = 1; i <= complete_reg_list->count; i++) {
        current_reg = complete_reg_list->registries[i];
        printf("complete -C %s %s\n", current_reg.path, current_reg.command);
      }
    }
  }
  else {
    int found = 0;
    for (int i = 1; i <= complete_reg_list->count; i++) {
      current_reg = complete_reg_list->registries[i];
      if (strcmp(reg_command, current_reg.command) == 0) {
        printf("complete -C %s %s\n", current_reg.path, current_reg.command);
        found = 1;
      }
    }
    if(found == 0) {
      printf("complete: %s: no completion specification\n", reg_command);
    }
  }
}

void complete_builtin(CompleteRegistryList *complete_reg_list, enum CompleteOptions option, char *reg_command, char *reg_path) {
  if (option == COMPLETE_COMMAND) {
    add_commplete_registory(complete_reg_list, option, reg_command, reg_path);
  }
  else if (option == COMPLETE_REMOVE) {
    remove_commplete_registory(complete_reg_list, reg_command);
  }
  else {
    print_commplete_registory(complete_reg_list, reg_command);
  }
}

char *get_job_state(enum JobState job_state) {
  char *current_state;
  if (job_state == JOB_RUNNING) {
    current_state = "Running";
  }
  else if (job_state == JOB_STOPPED) {
    current_state = "Stopped";
  }
  else {
    current_state = "Done";
  }

  return current_state;
}

void history_builtin(enum HistoryAction action, int num_of_entries, const char *history_file, int *history_pending_counter) {

  if (action == HISTORY_CLEAR) {
    clear_history();
  }
  else if (action == HISTORY_READ) {
    if(read_history(history_file) != 0) {
      perror("history");
    }
  }
  else if (action == HISTORY_WRITE) { 
    if(write_history(history_file) != 0) {
      perror("history");
    }
  }
  else if (action == HISTORY_APPEND) {
    if(append_history((*history_pending_counter), history_file) != 0) {
      perror("history");
    }
    (*history_pending_counter) = 0;
  }
  else {
    register HIST_ENTRY **the_list;
    register int i;
    int start_index;

    the_list = history_list();
    if (the_list) {
      if (num_of_entries == 0) {
        for (i = 0; the_list[i]; i++) {
          printf ("    %d  %s\n", i + history_base, the_list[i]->line);
        }
      }
      else {
        start_index = max(0, history_length - num_of_entries);
        for (i = start_index; the_list[i]; i++) {
          printf ("    %d  %s\n", i + history_base, the_list[i]->line);
        }
      }
    }
  }
  
}

char* search_path(const char *cmd) {
  if (cmd == NULL || *cmd == '\0') {
    return NULL;
  }

  const char *raw_path;
  char *env_path, *path_ptr, *dir;
  char *found_path = NULL;

  raw_path = dir_discovery();

  env_path = strdup(raw_path);

  if (env_path == NULL) {
    fprintf(stderr, "Memory Allocation Failed\n");
    return NULL;
  }

  path_ptr = env_path;

  while((dir = strsep(&path_ptr, ":")) != NULL) {

    if (*dir == '\0') {
      dir = ".";
    }

    char full_path[PATH_MAX];
    int length_needed = snprintf(full_path, sizeof(full_path), "%s/%s", dir, cmd);

    if (length_needed < 0 || (size_t) length_needed >= sizeof full_path) {
      fprintf(stderr, "Buffer too small (or encoding error)\n");
      continue;
    }

    struct stat path_stat;
    if (access(full_path, X_OK) == 0 && stat(full_path, &path_stat) == 0) {
      if (S_ISREG(path_stat.st_mode)) {
        found_path = strdup(full_path);
        break;
      }
    }
    
  }
  
  free(env_path);
  return found_path;
}

void print_command_location(const char *cmd) {
  char *full_path = search_path(cmd);
  if (full_path == NULL) {
    printf("%s: not found\n", cmd);
  } else {
    printf("%s is %s\n", cmd, full_path);
    free(full_path);
  }
}

int std_redirection(enum redirection_mode stdout_redirect_mode, enum redirection_mode stderr_redirect_mode, const char *stdout_output_file, const char *stderr_output_file) {
  int stdout_output_file_fd, stderr_output_file_fd;

  if (stdout_output_file != NULL) {
    if (stdout_redirect_mode == REDIRECT_OVERWRITE) {
      if ( (stdout_output_file_fd = open (stdout_output_file, O_WRONLY | O_CREAT | O_TRUNC, 0664)) == -1) {
        fprintf(stderr, "Failed to open file.\n");
        return -1;
      }
    } else {
      if ( (stdout_output_file_fd = open (stdout_output_file, O_WRONLY | O_CREAT | O_APPEND, 0664)) == -1) {
        fprintf(stderr, "Failed to open file.\n");
        return -1;
      }
    }

    if (dup2(stdout_output_file_fd, STDOUT_FILENO) == -1) {
      fprintf(stderr, "Failed to duplicate.\n");
      return -1;
    }

    close(stdout_output_file_fd);
  }

  if (stderr_output_file != NULL) {
    if(stderr_redirect_mode == REDIRECT_OVERWRITE) {
      if ( (stderr_output_file_fd = open (stderr_output_file, O_WRONLY | O_CREAT | O_TRUNC, 0664)) == -1) {
        fprintf(stderr, "Failed to open file.\n");
        return -1;
      }
    }else {
      if ( (stderr_output_file_fd = open (stderr_output_file, O_WRONLY | O_CREAT | O_APPEND, 0664)) == -1) {
        fprintf(stderr, "Failed to open file.\n");
        return -1;
      }  
    }
    

    if (dup2(stderr_output_file_fd, STDERR_FILENO) == -1) {
      fprintf(stderr, "Failed to duplicate.\n");
      return -1;
    }

    close(stderr_output_file_fd);
  }
  
  return 0;
}

int launch_pipeline(ParsedCommand commands[], size_t command_count, int *history_pending_counter, Launch *pid_list, JobList *jobs_list, CompleteRegistryList *complete_reg_list) {
  int prev_read = -1;
  pid_list->pgid = 0;
  pid_list->pid_count = 0;

  for (size_t i = 0; i < command_count; i++){
    int pipe_fd[2] = {-1, -1};
    int has_next = (i + 1 < command_count);

    if (has_next && pipe(pipe_fd) == -1) {
      perror("pipe");
      goto fail;
    }

    pid_t pid = fork();
    if (pid == -1) {
      perror("fork");
      if (has_next) {
        close(pipe_fd[0]);
        close(pipe_fd[1]);
      }
      goto fail;
    }

    if (pid == 0) {
      pid_t group_pid = (i == 0) ? 0 : pid_list->pgid;
      if(setpgid(0, group_pid) == -1) {
        perror("setpgid");
        _exit(EXIT_FAILURE);
      }

      if (prev_read != -1) {
        if (dup2(prev_read, STDIN_FILENO) == -1) _exit(EXIT_FAILURE);
        close(prev_read);
      }
      if (has_next) {
        close(pipe_fd[0]);
        if (dup2(pipe_fd[1], STDOUT_FILENO) == -1) _exit(EXIT_FAILURE);
        close(pipe_fd[1]);
      }
      int state = execute_command(commands[i], history_pending_counter, 1, jobs_list, complete_reg_list);
      _exit(state == -1 ? EXIT_FAILURE : EXIT_SUCCESS);
    }

    if (i == 0) pid_list->pgid = pid;

    if (setpgid(pid, pid_list->pgid) == -1 && errno != EACCES) {
      perror("setpgid parent");
    }
    pid_list->pids[pid_list->pid_count++] = pid;

    if (prev_read != -1) close(prev_read);
      if (has_next) {
        close(pipe_fd[1]);
        prev_read = pipe_fd[0];
      } 
      else {
        prev_read = -1;
      }
    }
    return 0;

  fail:
    if (prev_read != -1) close(prev_read);
    return -1;
}

int wait_pipeline(Launch *pid_list) {
  int child_status;
  int exit_code = 0;

  for(size_t i = 0; i < (size_t)pid_list->pid_count; i++) {
    if( waitpid(pid_list->pids[i], &child_status, 0) == -1 ) {
      exit_code = -1;
      perror("waitpid failed");
      continue;
    }
  }
  
  return exit_code;
}