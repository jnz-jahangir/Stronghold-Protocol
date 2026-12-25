#include <android/log.h>
#include <jni.h>
#include <unistd.h>

#include <cstdio>
#include <string>
#include <thread>

namespace node {
int Start(int argc, char* argv[]);
}

static void redirectLogs() {
  int channel[2];
  if (pipe(channel) != 0) return;
  setvbuf(stdout, nullptr, _IOLBF, 0);
  setvbuf(stderr, nullptr, _IONBF, 0);
  dup2(channel[1], STDOUT_FILENO);
  dup2(channel[1], STDERR_FILENO);
  close(channel[1]);
  std::thread([reader = channel[0]] {
    FILE* stream = fdopen(reader, "r");
    if (!stream) {
      close(reader);
      return;
    }
    char line[4096];
    while (fgets(line, sizeof(line), stream)) {
      __android_log_write(ANDROID_LOG_INFO, "StrongholdNode", line);
    }
    fclose(stream);
  }).detach();
}

static std::string fromJava(JNIEnv* env, jstring value) {
  const char* chars = env->GetStringUTFChars(value, nullptr);
  if (!chars) return {};
  std::string result(chars);
  env->ReleaseStringUTFChars(value, chars);
  return result;
}

extern "C" JNIEXPORT jint JNICALL
Java_io_github_sganggs_stronghold_android_LocalGameService_runNode(
    JNIEnv* env, jclass, jstring script, jstring readyFile, jint port) {
  std::string executable = "node";
  std::string entry = fromJava(env, script);
  std::string ready = fromJava(env, readyFile);
  if (env->ExceptionCheck()) return 1;
  std::string listenPort = std::to_string(port);
  char* args[] = {executable.data(), entry.data(), ready.data(), listenPort.data(), nullptr};
  redirectLogs();
  return node::Start(4, args);
}
