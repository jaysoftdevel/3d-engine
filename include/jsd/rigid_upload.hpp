#pragma once

namespace jsd {

// A rigid asset may be built by a worker. In that case the caller installs a
// scoped dispatcher on that worker. The render thread executes each borrowed
// operation before dispatch returns. Nothing outlives the source buffers.
// Normal synchronous imports and later draws require no dispatcher.
class RigidUpload {
public:
    enum class Kind { Create, Stage, Release };
    struct Task {
        Kind kind;
        void* context;
        void (*invoke)(void*);
        void operator()() const { invoke(context); }
    };

    class Scope {
        RigidUpload* previous_;
    public:
        explicit Scope(RigidUpload& receiver):previous_(current_) { current_=&receiver; }
        ~Scope() { current_=previous_; }
        Scope(const Scope&)=delete;
        Scope& operator=(const Scope&)=delete;
    };

    // Check between costly decode batches as well as at renderer calls.
    static void checkpoint() {
        if (current_) current_->checkCancelled();
    }
    static bool active() noexcept { return current_!=nullptr; }
    template<class Fn>
    static void run(Fn work,Kind kind=Kind::Create) {
        if (!current_) { work(); return; }
        current_->dispatch({kind,&work,[](void* p){ (*static_cast<Fn*>(p))(); }});
    }
protected:
    virtual void checkCancelled()=0;
    virtual void dispatch(Task)=0;
    ~RigidUpload()=default;
private:
    static inline thread_local RigidUpload* current_{};
};
}
