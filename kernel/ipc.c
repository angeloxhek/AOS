#include <kernel/internal.h>

// -------------------------
//           IPC
// -------------------------

int64_t ipc_forward(apid_t dest_pid, message_t* user_msg) {
	if (!user_msg) return SYS_RES_INVALID;
    msg_node_t* node = (msg_node_t*)kernel_malloc(sizeof(msg_node_t));
    if (!node) return SYS_RES_KERNEL_ERR;
    kernel_memset(node, 0, sizeof(msg_node_t));
    node->msg = *user_msg;

    uint64_t irq = hal_irq_save();

    process_t* target = get_process_by_id(dest_pid);
    if (!target) {
        hal_irq_restore(irq);
        kernel_free(node);
        return SYS_RES_NOTFOUND;
    }

    if (target->peb_phys_page != 0) {
        void* kvirt = temp_map(target->peb_phys_page);
        aos_peb_t* peb = (aos_peb_t*)kvirt;

        if (peb->pending_msgs >= target->ipc_queue_limit) {
            temp_unmap(kvirt);
            hal_irq_restore(irq);
            kernel_free(node);
            return SYS_RES_ALREADY;
        }
        temp_unmap(kvirt);
    }

    if (target->msg_queue_tail) target->msg_queue_tail->next = node;
    else target->msg_queue_head = node;
    target->msg_queue_tail = node;

    if (ready_queue) {
        thread_t* th = ready_queue;
        do {
            if (th->owner != 0 && th->owner->id == dest_pid) {
                if (th->state == THREAD_BLOCKED && th->waiting_for_msg) {
                    th->state = THREAD_READY;
                    th->waiting_for_msg = 0;
                    break;
                }
            }
            th = th->next;
        } while (th && th != ready_queue);
    }

    if (target->peb_phys_page != 0) {
        void* kvirt = temp_map(target->peb_phys_page);
        aos_peb_t* peb = (aos_peb_t*)kvirt;

        peb->pending_msgs++;

        temp_unmap(kvirt);
    }

    hal_irq_restore(irq);

    return SYS_RES_OK;
}

int64_t ipc_requeue(message_t* user_msg) {
	kassert(KGUARD_DETECT, "IPC without thread/owner",
			!current_thread || !current_thread->owner,
			current_thread,
			current_thread ? current_thread->owner : 0,
			(uint64_t)user_msg);
    return ipc_forward(current_thread->owner->id, user_msg);
}

static uint64_t id = 1;
static spinlock_t idsp;

int64_t ipc_send(apid_t dest_pid, message_t* user_msg) {
	kassert(KGUARD_DETECT, "IPC without thread/owner",
			!current_thread || !current_thread->owner,
			current_thread,
			current_thread ? current_thread->owner : 0,
			dest_pid,
			(uint64_t)user_msg);
	if (!user_msg) return SYS_RES_INVALID;
	spinlock_acquire(&idsp);
    user_msg->sender_pid = current_thread->owner->id;
	user_msg->id = id++;
	user_msg->flags |= MSG_FLAG_NEW_ID;
	spinlock_release(&idsp);
	int64_t res = ipc_forward(dest_pid, user_msg);
    return (res == SYS_RES_OK) ? (int64_t)user_msg->id : res;
}

int64_t ipc_reply(message_t* in_msg, message_t* out_msg) {
	kassert(KGUARD_DETECT, "IPC without thread/owner",
			!current_thread || !current_thread->owner,
			current_thread,
			current_thread ? current_thread->owner : 0,
			(uint64_t)in_msg,
			(uint64_t)out_msg);
	if (!in_msg || !out_msg) return SYS_RES_INVALID;
    out_msg->sender_pid = current_thread->owner->id;
	out_msg->id = in_msg->id;
	out_msg->flags &= ~MSG_FLAG_NEW_ID;
	if (out_msg->flags == MSG_FLAG_NONE) out_msg->flags |= MSG_FLAG_NORMAL;
    int64_t res = ipc_forward(in_msg->sender_pid, out_msg);
    return (res == SYS_RES_OK) ? (int64_t)out_msg->id : res;
}

static int __ipc_pop_msg(message_t* out_msg) {
	kassert(KGUARD_DETECT, "IPC without thread/owner",
			!current_thread || !current_thread->owner,
			current_thread,
			current_thread ? current_thread->owner : 0,
			(uint64_t)out_msg);
    if (!current_thread->owner->msg_queue_head) return -1;
    msg_node_t* node = current_thread->owner->msg_queue_head;
    current_thread->owner->msg_queue_head = node->next;

    if (!current_thread->owner->msg_queue_head) current_thread->owner->msg_queue_tail = 0;

    if (current_thread->owner->peb_phys_page != 0) {
        void* kvirt = temp_map(current_thread->owner->peb_phys_page);
        aos_peb_t* peb = (aos_peb_t*)kvirt;
        kassert(KGUARD_DETECT, "IPC queue and PEB message count disagree",
                peb->pending_msgs == 0, current_thread->owner,
                current_thread->owner->msg_queue_head, peb->pending_msgs);
        peb->pending_msgs--;

        temp_unmap(kvirt);
    }

    *out_msg = node->msg;
    kernel_free(node);
    return 0;
}

int64_t ipc_try_receive(message_t* out_msg) {
    uint64_t irq = hal_irq_save();
    int res = __ipc_pop_msg(out_msg);
    hal_irq_restore(irq);
    return res ? SYS_RES_QUEUE_EMPTY : SYS_RES_OK;
}

void ipc_cleanup_process(process_t* proc) {
    kassert(KGUARD_DETECT, "IPC cleanup without process", !proc, proc);
    msg_node_t* node = proc->msg_queue_head;
    while (node) {
        msg_node_t* next = node->next;
        kernel_free(node);
        node = next;
    }
    proc->msg_queue_head = 0;
    proc->msg_queue_tail = 0;
    kassert(KGUARD_DETECT, "IPC queue links remain after process cleanup",
            proc->msg_queue_head || proc->msg_queue_tail, proc, proc->id);
}

int64_t ipc_receive(message_t* out_msg) {
    while (1) {
        uint64_t irq = hal_irq_save();
        current_thread->waiting_for_msg = 1;
        current_thread->state = THREAD_BLOCKED;
        if (__ipc_pop_msg(out_msg) != 0) {
            schedule();
            hal_irq_restore(irq);
            continue;
        }
        current_thread->state = THREAD_READY;
        current_thread->waiting_for_msg = 0;
        hal_irq_restore(irq);
        return SYS_RES_OK;
    }
}
