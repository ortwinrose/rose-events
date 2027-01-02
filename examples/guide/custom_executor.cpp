// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Ortwin Rose
// The how-to guide "Run handlers on a thread of your choice": docs/how-to/custom-executor.md shows
// the sections between the markers.
#include <chrono>
#include <condition_variable>
#include <iostream>
#include <memory>
#include <mutex>
#include <queue>
#include <thread>
#include <utility>
#include <rose-events/AsyncEvent.h>

using rose_events::AsyncEvent;
using rose_events::Subscription;
using rose_events::Task;

namespace {
// Stands in for the event loop of a UI framework
class UiLoop final {
public:
   void post(Task task) {
      {
         const std::lock_guard lock(myMutex);
         myTasks.push(std::move(task));
      }
      myWakeUp.notify_one();
   }

   // Runs the tasks on the calling thread, until one of them calls quit()
   void run() {
      while (!myQuit) {
         next()();
      }
   }

   void quit() { myQuit = true; }

   bool isCurrentThread() const { return std::this_thread::get_id() == myThreadId; }

private:
   Task next() {
      std::unique_lock lock(myMutex);
      myWakeUp.wait(lock, [this] { return !myTasks.empty(); });
      Task task = std::move(myTasks.front());
      myTasks.pop();
      return task;
   }

   const std::thread::id myThreadId = std::this_thread::get_id();
   std::mutex myMutex;
   std::condition_variable myWakeUp;
   std::queue<Task> myTasks;
   bool myQuit = false;   // used by the UI thread only
};

UiLoop& ui() {
   static UiLoop loop;
   return loop;
}

// --8<-- [start:executor]
// The executor: hands a task to the UI thread, and returns at once
void postToUi(Task task) {
   ui().post(std::move(task));
}
// --8<-- [end:executor]

// --8<-- [start:logic]
// Business logic: works on its own thread, and knows nothing about the UI
class Download final {
public:
   AsyncEvent<void(int)> progressed;

   Download() = default;
   Download(const Download&) = delete;
   Download& operator= (const Download&) = delete;
   Download(Download&&) = delete;
   Download& operator= (Download&&) = delete;
   ~Download() {
      if (myThread.joinable()) {
         myThread.join();
      }
   }

   void start() {
      myThread = std::thread([this] {
         for (int percent = 25; percent <= 100; percent += 25) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));   // loads a part
            progressed(percent);
         }
      });
   }

private:
   std::thread myThread;
};
// --8<-- [end:logic]

// --8<-- [start:view]
// Lives on the UI thread
class DownloadView final {
   using Passkey = rose_events::Passkey<DownloadView>;

public:
   static std::shared_ptr<DownloadView> create(Download& download) {
      auto view = std::make_shared<DownloadView>(Passkey {});
      view->mySubs = download.progressed.subscribe(view, &DownloadView::show, postToUi);
      return view;
   }

   explicit DownloadView(Passkey) {}
   DownloadView(const DownloadView&) = delete;
   DownloadView& operator= (const DownloadView&) = delete;
   DownloadView(DownloadView&&) = delete;
   DownloadView& operator= (DownloadView&&) = delete;
   ~DownloadView() {
      std::cout << "View destroyed on the UI thread: " << ui().isCurrentThread() << '\n';
   }

private:
   void show(int percent) {   // runs on the UI thread, so it may update the window
      std::cout << percent << " %, on the UI thread: " << ui().isCurrentThread() << '\n';
      if (percent == 100) {
         ui().quit();
      }
   }

   Subscription mySubs;
};
// --8<-- [end:view]
}   // namespace

int main() {
   std::cout << std::boolalpha;
   // --8<-- [start:main]
   Download download;
   auto view = DownloadView::create(download);
   download.start();

   ui().run();     // the event loop of the UI framework
   view.reset();   // the UI closes the view
   // --8<-- [end:main]
}
