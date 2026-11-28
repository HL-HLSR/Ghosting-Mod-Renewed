#pragma once
// A lock and a condition variable on Win32 SRW primitives, shaped like std::mutex / std::condition_variable
// for std::lock_guard / std::unique_lock. VS2013's std:: versions run on ConcRT, which takes a reference on
// the module it lives in: client.dll then outlived the engine's FreeLibrary and its static destructors ran
// at process exit, after vgui and tier0 had gone (lab 2026-11-24: every quit crashed in ~CHud). These need
// no runtime, hold no reference and have nothing to destroy.
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

class GhMutex {
public:
	GhMutex() { InitializeSRWLock(&lock_); }
	void lock() { AcquireSRWLockExclusive(&lock_); }
	void unlock() { ReleaseSRWLockExclusive(&lock_); }
	bool try_lock() { return TryAcquireSRWLockExclusive(&lock_) != FALSE; }
	SRWLOCK* native() { return &lock_; }
private:
	GhMutex(const GhMutex&);
	GhMutex& operator=(const GhMutex&);
	SRWLOCK lock_;
};

class GhCondVar {
public:
	GhCondVar() { InitializeConditionVariable(&cv_); }
	void notify_one() { WakeConditionVariable(&cv_); }
	void notify_all() { WakeAllConditionVariable(&cv_); }
	// lock: a locked std::unique_lock<GhMutex>.
	template <class Lock, class Pred> void wait(Lock& lock, Pred pred) {
		while (!pred())
			SleepConditionVariableSRW(&cv_, lock.mutex()->native(), INFINITE, 0);
	}
private:
	GhCondVar(const GhCondVar&);
	GhCondVar& operator=(const GhCondVar&);
	CONDITION_VARIABLE cv_;
};
#else
#include <pthread.h>

class GhMutex {
public:
	GhMutex() { pthread_mutex_init(&lock_, NULL); }
	~GhMutex() { pthread_mutex_destroy(&lock_); }
	void lock() { pthread_mutex_lock(&lock_); }
	void unlock() { pthread_mutex_unlock(&lock_); }
	bool try_lock() { return pthread_mutex_trylock(&lock_) == 0; }
	pthread_mutex_t* native() { return &lock_; }
private:
	GhMutex(const GhMutex&);
	GhMutex& operator=(const GhMutex&);
	pthread_mutex_t lock_;
};

class GhCondVar {
public:
	GhCondVar() { pthread_cond_init(&cv_, NULL); }
	~GhCondVar() { pthread_cond_destroy(&cv_); }
	void notify_one() { pthread_cond_signal(&cv_); }
	void notify_all() { pthread_cond_broadcast(&cv_); }
	template <class Lock, class Pred> void wait(Lock& lock, Pred pred) {
		while (!pred())
			pthread_cond_wait(&cv_, lock.mutex()->native());
	}
private:
	GhCondVar(const GhCondVar&);
	GhCondVar& operator=(const GhCondVar&);
	pthread_cond_t cv_;
};
#endif
