/** Route the single modal. Only the copy pump remains active without input. */
#include "kos/timer.h"
#include "files.h"

static uint8_t last_verify;
static unsigned long last_draw;

/** Route a captured event, or perform one filesystem step after an empty poll. */
int file_turn(struct ui_menu *menu, const struct ui_event *event, int timer)
{
    int action=0, rc;
    if (event) {
        int key=file_modal.form==DELETE_FORM ? (event->key=='Y' ? 'Y' : 'y') : '\r';
        action=ui_confirm_event(menu,event,&file_button,file_modal.form==COPYING ? 0 : key);
        if (action<0) return action;
    }
    if (file_modal.form==COPYING) {
        unsigned long now;
        if (action) copy_abort(COPY_CANCELLED);
        if (!copy.stage || copy_turn()) {
            if (copy.may_exist)
                return file_finish(job.cwd,copy.status,0,copy.status ? "Copy incomplete" : "Copy complete");
            if (copy.status==-KOS_EEXIST || copy.status==-KOS_EROFS)
                return file_edit_again(file_reason(copy.status));
            return file_outcome("Copy stopped",job.cwd,file_reason(copy.status));
        }
        rc=timer_now(timer,&now);
        if (rc) return rc;
        if (last_verify!=copy.verifying) {
            last_verify=copy.verifying;
            rc=file_panel("Verifying copy",job.cwd,0,"Cancel");
        }
        if (!rc && (!last_draw || now-last_draw>=2740UL)) {
            last_draw=now;
            rc=file_progress();
        }
        return rc ? rc : FILES;
    }
    if (action==UI_CONFIRM_CANCEL || (file_modal.form==OUTCOME && action)) {
        job.request[0]=0;
        return file_save(1);
    }
    if (action==UI_CONFIRM_ACCEPT) {
        if (file_modal.draft_full) return FILES;
        last_draw=0;
        last_verify=0;
        return file_apply();
    }
    if (file_modal.form==NAME_FORM && event && event->key) {
        rc=ui_edit_key(job.args,12,event->key);
        if (rc==-KOS_ENOSPC || rc==UI_EDIT_CHANGED) {
            file_modal.draft_full=rc==-KOS_ENOSPC;
            rc=file_field(file_modal.draft_full ? "Name too long" : 0);
            if (rc) return rc;
        }
    }
    return FILES;
}
