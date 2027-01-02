// Host unit test for scene_manager_stop() idempotency and stack clearing
// (applications/services/gui/scene_manager.c).
#include <furi.h>
#include "scene_manager.c"

#include <assert.h>
#include <stdio.h>

typedef enum {
    TestSceneStart,
    TestSceneActive,
    TestSceneNested,
    TestSceneCount,
} TestScene;

typedef struct {
    SceneManager* sm;
    int enter_count[TestSceneCount];
    int exit_count[TestSceneCount];
    bool has_start_on_exit[TestSceneCount];
    bool usb_uart_bridge_active;
    void* usb_uart_state;
    int usb_uart_disable_count;
} TestContext;

static void test_scene_on_enter(void* context, TestScene scene) {
    TestContext* ctx = context;
    ctx->enter_count[scene]++;
}

static void test_scene_on_exit(void* context, TestScene scene) {
    TestContext* ctx = context;
    ctx->exit_count[scene]++;
    ctx->has_start_on_exit[scene] = scene_manager_has_previous_scene(ctx->sm, TestSceneStart);
}

static void start_on_enter(void* context) {
    test_scene_on_enter(context, TestSceneStart);
}
static bool start_on_event(void* context, SceneManagerEvent event) {
    UNUSED(context);
    UNUSED(event);
    return false;
}
static void start_on_exit(void* context) {
    test_scene_on_exit(context, TestSceneStart);
}

static void active_on_enter(void* context) {
    TestContext* ctx = context;
    test_scene_on_enter(context, TestSceneActive);
    if(!ctx->usb_uart_state) {
        ctx->usb_uart_state = malloc(64);
        ctx->usb_uart_bridge_active = true;
    }
}
static bool active_on_event(void* context, SceneManagerEvent event) {
    UNUSED(context);
    UNUSED(event);
    return false;
}
static void active_on_exit(void* context) {
    TestContext* ctx = context;
    test_scene_on_exit(context, TestSceneActive);
    if(!scene_manager_has_previous_scene(ctx->sm, TestSceneStart)) {
        if(ctx->usb_uart_bridge_active) {
            ctx->usb_uart_bridge_active = false;
            ctx->usb_uart_disable_count++;
        }
        if(ctx->usb_uart_state) {
            free(ctx->usb_uart_state);
            ctx->usb_uart_state = NULL;
        }
    }
}

static void nested_on_enter(void* context) {
    test_scene_on_enter(context, TestSceneNested);
}
static bool nested_on_event(void* context, SceneManagerEvent event) {
    UNUSED(context);
    UNUSED(event);
    return false;
}
static void nested_on_exit(void* context) {
    TestContext* ctx = context;
    test_scene_on_exit(context, TestSceneNested);
    if(!scene_manager_has_previous_scene(ctx->sm, TestSceneStart)) {
        if(ctx->usb_uart_bridge_active) {
            ctx->usb_uart_bridge_active = false;
            ctx->usb_uart_disable_count++;
        }
        if(ctx->usb_uart_state) {
            free(ctx->usb_uart_state);
            ctx->usb_uart_state = NULL;
        }
    }
}

static const AppSceneOnEnterCallback on_enter_handlers[] = {
    [TestSceneStart] = start_on_enter,
    [TestSceneActive] = active_on_enter,
    [TestSceneNested] = nested_on_enter,
};

static const AppSceneOnEventCallback on_event_handlers[] = {
    [TestSceneStart] = start_on_event,
    [TestSceneActive] = active_on_event,
    [TestSceneNested] = nested_on_event,
};

static const AppSceneOnExitCallback on_exit_handlers[] = {
    [TestSceneStart] = start_on_exit,
    [TestSceneActive] = active_on_exit,
    [TestSceneNested] = nested_on_exit,
};

static const SceneManagerHandlers test_handlers = {
    .on_enter_handlers = on_enter_handlers,
    .on_event_handlers = on_event_handlers,
    .on_exit_handlers = on_exit_handlers,
    .scene_num = TestSceneCount,
};

// 1. scene_manager_stop() empties scene_id_stack and is idempotent across repeated calls.
static void test_stop_is_idempotent_and_clears_stack(void) {
    TestContext ctx = {0};
    SceneManager* sm = scene_manager_alloc(&test_handlers, &ctx);
    ctx.sm = sm;

    scene_manager_next_scene(sm, TestSceneStart);
    scene_manager_next_scene(sm, TestSceneActive);
    assert(SceneManagerIdStack_size(sm->scene_id_stack) == 2);
    assert(ctx.exit_count[TestSceneActive] == 0);

    scene_manager_stop(sm);
    assert(SceneManagerIdStack_size(sm->scene_id_stack) == 0);
    assert(ctx.exit_count[TestSceneActive] == 1);
    assert(!ctx.has_start_on_exit[TestSceneActive]);
    assert(!ctx.usb_uart_bridge_active);
    assert(ctx.usb_uart_state == NULL);
    assert(ctx.usb_uart_disable_count == 1);

    // Calling scene_manager_stop() again on an empty stack must do nothing.
    scene_manager_stop(sm);
    assert(SceneManagerIdStack_size(sm->scene_id_stack) == 0);
    assert(ctx.exit_count[TestSceneActive] == 1);
    assert(ctx.usb_uart_disable_count == 1);

    scene_manager_free(sm);
}

// 2. Normal Back-button exit followed by trailing scene_manager_stop() runs on_exit once.
static void test_normal_back_exit_then_stop_runs_on_exit_once(void) {
    TestContext ctx = {0};
    SceneManager* sm = scene_manager_alloc(&test_handlers, &ctx);
    ctx.sm = sm;

    scene_manager_next_scene(sm, TestSceneStart);
    assert(ctx.enter_count[TestSceneStart] == 1);
    assert(ctx.exit_count[TestSceneStart] == 0);

    // Back from start scene exits the scene and empties the stack.
    bool consumed = scene_manager_handle_back_event(sm);
    assert(!consumed);
    assert(SceneManagerIdStack_size(sm->scene_id_stack) == 0);
    assert(ctx.exit_count[TestSceneStart] == 1);

    // Trailing scene_manager_stop() (e.g. after view_dispatcher_run() or in nfc_app_free())
    // must be a no-op with no double teardown.
    scene_manager_stop(sm);
    assert(ctx.exit_count[TestSceneStart] == 1);

    scene_manager_free(sm);
}

// 3. Navigating Active <-> Nested preserves bridge; forced close from Nested tears it down.
static void test_nested_navigation_and_forced_close(void) {
    TestContext ctx = {0};
    SceneManager* sm = scene_manager_alloc(&test_handlers, &ctx);
    ctx.sm = sm;

    scene_manager_next_scene(sm, TestSceneStart);
    scene_manager_next_scene(sm, TestSceneActive);
    assert(ctx.usb_uart_bridge_active);
    assert(ctx.usb_uart_state != NULL);

    // Navigate to Nested (e.g. GpioSceneUsbUart -> GpioSceneUsbUartCfg).
    scene_manager_next_scene(sm, TestSceneNested);
    assert(ctx.exit_count[TestSceneActive] == 1);
    assert(ctx.has_start_on_exit[TestSceneActive]);
    assert(ctx.usb_uart_bridge_active);
    assert(ctx.usb_uart_state != NULL);
    assert(ctx.usb_uart_disable_count == 0);

    // Navigate back to Active (e.g. GpioSceneUsbUartCfg -> GpioSceneUsbUart).
    assert(scene_manager_handle_back_event(sm));
    assert(ctx.exit_count[TestSceneNested] == 1);
    assert(ctx.has_start_on_exit[TestSceneNested]);
    assert(ctx.usb_uart_bridge_active);
    assert(ctx.usb_uart_state != NULL);
    assert(ctx.usb_uart_disable_count == 0);

    // Enter Nested again and simulate forced close (loader close).
    scene_manager_next_scene(sm, TestSceneNested);
    assert(ctx.usb_uart_bridge_active);
    scene_manager_stop(sm);
    assert(SceneManagerIdStack_size(sm->scene_id_stack) == 0);
    assert(ctx.exit_count[TestSceneNested] == 2);
    assert(!ctx.has_start_on_exit[TestSceneNested]);
    assert(!ctx.usb_uart_bridge_active);
    assert(ctx.usb_uart_state == NULL);
    assert(ctx.usb_uart_disable_count == 1);

    // Second stop is a safe no-op.
    scene_manager_stop(sm);
    assert(ctx.exit_count[TestSceneNested] == 2);
    assert(ctx.usb_uart_disable_count == 1);

    scene_manager_free(sm);
}

// 4. Stopping an empty SceneManager (e.g. failed file load before pushing any scene) is a no-op.
static void test_stop_on_empty_stack_is_noop(void) {
    TestContext ctx = {0};
    SceneManager* sm = scene_manager_alloc(&test_handlers, &ctx);
    ctx.sm = sm;

    scene_manager_stop(sm);
    for(int i = 0; i < TestSceneCount; i++) {
        assert(ctx.exit_count[i] == 0);
    }

    scene_manager_free(sm);
}

int main(void) {
    test_stop_is_idempotent_and_clears_stack();
    test_normal_back_exit_then_stop_runs_on_exit_once();
    test_nested_navigation_and_forced_close();
    test_stop_on_empty_stack_is_noop();
    printf("scene_manager host tests passed\n");
    return 0;
}
