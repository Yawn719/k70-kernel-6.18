# SPDX-License-Identifier: GPL-2.0-only
"""Exercise OS4 request handling without a phone, firmware or root."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[4]
BOARD = ROOT / 'drivers/platform/xiaomi/vermeer'


def functions(name, start, end):
    source = (BOARD / name).read_text()
    first = source.index(start)
    return source[first:source.index(end, first)]


class ServiceTests(unittest.TestCase):
    def test_ucsi_glink_aborted_transactions(self):
        src = (ROOT / 'drivers/usb/typec/ucsi/ucsi_glink.c').read_text()
        code = r'''
#include <assert.h>
#include <stdbool.h>
#include <errno.h>
#include <string.h>
typedef unsigned char u8;
struct completion { int done; };
struct ucsi { int quirks, flags, ntfy; struct completion complete; };
#define UCSI_PPM_OFFLINE 3
#define READ_ONCE(v) (v)
#define UCSI_CONTROL 8
#define UCSI_SET_NOTIFICATION_ENABLE 5
#define PMIC_GLINK_OWNER_USBC 32779
#define MSG_TYPE_REQ_RESP 1
#define UC_UCSI_READ_BUF_REQ 0x11
#define UC_UCSI_WRITE_BUF_REQ 0x12
struct hdr { int owner, type, opcode; };
struct ucsi_read_buf_req_msg { struct hdr hdr; };
struct ucsi_write_buf_req_msg { struct hdr hdr; u8 buf[48]; };
#define mutex_lock(l) assert(!ucsi->state_lock)
#define mutex_unlock(l) assert(!ucsi->state_lock)
#define set_bit(n,p) (*(p) |= 1 << (n))
#define clear_bit(n,p) (*(p) &= ~(1 << (n)))
struct pmic_glink_ucsi {
    struct ucsi *ucsi;
    struct completion read_ack, write_ack, *pending_ack, *drain_ack;
    bool pd_running, restart, ucsi_registered, removing;
    unsigned retries, recovery_attempts;
    int ack_status, state_lock;
    u8 read_buf[48];
};
#define UCSI_FREEZE_CONNECTOR_WORK 4
#define UCSI_BUF_SIZE 48
#define SERVREG_SERVICE_STATE_UP 1
#define lockdep_assert_held(p) ((void)0)
#define spin_lock_irqsave(l,f) do { assert(!*(l)); *(l)=1; (f)=0; } while (0)
#define spin_unlock_irqrestore(l,f) do { assert(*(l) && !(f)); *(l)=0; } while (0)
#define reinit_completion(c) ((c)->done=0)
#define complete(c) ((c)->done++)
static int schedules, registrations, unregisters, registration_error;
struct work_struct { int unused; };
#define container_of(work,type,member) ((type *)(work))
#define to_delayed_work(work) (work)
#define schedule_delayed_work(w,t) (schedules++)
#define mod_delayed_work(q,w,t) (schedules++)
#define cancel_work_sync(w) ((void)0)
#define ucsi_register(c) (registrations++,registration_error)
#define ucsi_unregister(c) (unregisters++)
#define dev_err_ratelimited(...) ((void)0)
#define wait_for_completion_timeout(c,t) ((c)->done)
#define pmic_glink_send(client,req,len) transmit(ucsi,req)
static int mode;
static int transmit(struct pmic_glink_ucsi *u, void *req);
'''
        for name in ('restart_locked', 'xfer', 'ack', 'pdr_notify', 'recover', 'register'):
            index = src.index(' pmic_glink_ucsi_' + name + '(')
            code += src[src.rindex('\nstatic ', 0, index):src.index('\n}', index)+2]
        code += r'''
static int transmit(struct pmic_glink_ucsi *u, void *req) {
    u8 buf[48]={42};
    assert(!u->state_lock);
    switch (mode) {
    case 1: pmic_glink_ucsi_ack(u,&u->read_ack,buf,-EIO); break;
    case 2: pmic_glink_ucsi_pdr_notify(u,0); break;
    case 3: return -EAGAIN;
    case 4: pmic_glink_ucsi_ack(u,&u->write_ack,NULL,0); break;
    case 6: break;
    case 9:
        pmic_glink_ucsi_ack(u,&u->read_ack,buf,0);
        break;
    case 7:
        assert(((struct ucsi_write_buf_req_msg *)req)->buf[UCSI_CONTROL]==5);
        assert(u->pending_ack==&u->write_ack);
        pmic_glink_ucsi_ack(u,&u->write_ack,NULL,0);
        break;
    case 8:
        pmic_glink_ucsi_pdr_notify(u,0);
        pmic_glink_ucsi_pdr_notify(u,1);
        break;
    case 5: pmic_glink_ucsi_ack(u,&u->read_ack,NULL,-EMSGSIZE); break;
    default: pmic_glink_ucsi_ack(u,&u->read_ack,buf,0);
    }
    return 0;
}
int main(void) {
    struct ucsi core={4};
    struct pmic_glink_ucsi u={.ucsi=&core};
    int errors[]={0,-EIO,-ECONNRESET,-EAGAIN,-ETIMEDOUT,-EMSGSIZE};
    assert(pmic_glink_ucsi_xfer(&u,NULL,0,&u.read_ack,false)==-ENOTCONN);
    for (mode=0; mode<6; mode++) {
        if (u.restart) {
            pmic_glink_ucsi_pdr_notify(&u,1);
            pmic_glink_ucsi_register((void *)&u);
        }
        u.pd_running=true;
        u.read_buf[0]=0;
        assert(pmic_glink_ucsi_xfer(&u,NULL,0,&u.read_ack,false)==errors[mode]);
        assert(!u.pending_ack && !u.state_lock);
        if (mode==4) {
            assert(u.drain_ack==&u.read_ack);
            assert(pmic_glink_ucsi_xfer(&u,NULL,0,&u.read_ack,false)==-EAGAIN);
            pmic_glink_ucsi_ack(&u,&u.write_ack,NULL,0);
            assert(u.drain_ack==&u.read_ack);
        }
        u8 late[48]={13};
        pmic_glink_ucsi_ack(&u,&u.read_ack,late,0);
        assert(u.read_buf[0]==(mode ? 0 : 42));
    }
    assert(u.ucsi_registered && registrations==2 && unregisters==1);
    pmic_glink_ucsi_pdr_notify(&u,0);
    pmic_glink_ucsi_pdr_notify(&u,1);
    assert(u.restart && u.pd_running && core.flags && core.complete.done);
    assert(pmic_glink_ucsi_xfer(&u,NULL,0,&u.read_ack,false)==-ENOTCONN);
    registration_error=-EIO;
    int before=schedules;
    for (int i=0; i<4; i++) pmic_glink_ucsi_register((void *)&u);
    assert(!u.ucsi_registered && unregisters==2 && schedules==before+3);
    registration_error=0;
    pmic_glink_ucsi_pdr_notify(&u,0);
    pmic_glink_ucsi_pdr_notify(&u,1);
    pmic_glink_ucsi_register((void *)&u);
    assert(u.ucsi_registered && !u.restart && !u.retries && !core.flags);
    /* The original read ACK never arrives. Only the probe write succeeds. */
    mode=6;
    assert(pmic_glink_ucsi_xfer(&u,NULL,0,&u.read_ack,false)==-ETIMEDOUT);
    assert(u.restart && u.drain_ack==&u.read_ack);
    mode=7;
    pmic_glink_ucsi_register((void *)&u);
    assert(u.ucsi_registered && !u.restart && !u.drain_ack);
    mode=0;
    core.ntfy=1;
    assert(!pmic_glink_ucsi_xfer(&u,NULL,0,&u.read_ack,false));
    assert(!u.recovery_attempts);
    mode=6;
    assert(pmic_glink_ucsi_xfer(&u,NULL,0,&u.write_ack,false)==-ETIMEDOUT);
    mode=0;
    pmic_glink_ucsi_register((void *)&u);
    assert(u.ucsi_registered && !u.restart && !u.drain_ack);
    assert(!pmic_glink_ucsi_xfer(&u,NULL,0,&u.read_ack,false));
    mode=6;
    assert(pmic_glink_ucsi_xfer(&u,NULL,0,&u.read_ack,false)==-ETIMEDOUT);
    before=schedules;
    for (int i=0;i<5;i++) pmic_glink_ucsi_register((void *)&u);
    assert(u.restart && u.recovery_attempts==3 && schedules==before+2);
    pmic_glink_ucsi_pdr_notify(&u,0);
    pmic_glink_ucsi_pdr_notify(&u,1);
    pmic_glink_ucsi_register((void *)&u);
    assert(!u.restart && !u.recovery_attempts && u.ucsi_registered);
    assert(pmic_glink_ucsi_xfer(&u,NULL,0,&u.read_ack,false)==-ETIMEDOUT);
    mode=8;
    pmic_glink_ucsi_register((void *)&u);
    assert(!u.restart && u.ucsi_registered && !u.pending_ack && !u.drain_ack);
    mode=6;
    assert(pmic_glink_ucsi_xfer(&u,NULL,0,&u.read_ack,false)==-ETIMEDOUT);
    mode=9;
    pmic_glink_ucsi_register((void *)&u);
    assert(u.restart && u.drain_ack==&u.write_ack && !u.ucsi_registered);
    u.removing=true;
    pmic_glink_ucsi_pdr_notify(&u,1);
    assert(!u.pd_running && !u.drain_ack);
    core.quirks=0;
    mode=0;
    assert(!pmic_glink_ucsi_xfer(&u,NULL,0,&u.read_ack,false));
    assert(u.read_buf[0]==42);
}
'''
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / 'ucsi-ack'
            subprocess.run(['cc', '-Wall', '-Werror', '-x', 'c', '-', '-o', binary],
                           input=code, text=True, check=True)
            subprocess.run([binary], check=True)

    def test_usb_connector_suspend_events(self):
        batt = (ROOT / 'drivers/power/supply/vermeer_battery.c').read_text()
        ucsi = (ROOT / 'drivers/usb/typec/ucsi/ucsi.c').read_text()
        code = r'''
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
typedef uint32_t u32, __le32;
struct pmic_glink_hdr { u32 owner, type, opcode; };
struct notifier_block { int dummy; };
struct vermeer_batt_dev {
    bool suspending, service_up, waiting;
    int wq, pending_notify, notify_work, poll_work, rx_lock, notify_dev;
    u32 rx_opcode, rx_len;
    char rx_buf[16];
};
struct ucsi_connector { int work; };
struct ucsi {
    int ntfy, quirks, flags, dev;
    struct { int num_connectors; } cap;
    struct ucsi_connector *connector;
};
static struct vermeer_batt_dev b;
static int wakes, normal, frozen, complete_count;
#define container_of(n,t,m) (&b)
#define PM_SUSPEND_PREPARE 1
#define PM_POST_SUSPEND 2
#define NOTIFY_DONE 0
#define BC_NOTIFY_IND 7
#define BC_USB_STATUS_GET 0x32
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x,v) ((x)=(v))
#define spin_lock_irqsave(l,f) do { assert(!*(l)); *(l)=1; (f)=0; } while (0)
#define spin_unlock_irqrestore(l,f) do { assert(*(l) && !(f)); *(l)=0; } while (0)
#define atomic_set(p,v) (*(p)=(v))
static int atomic_xchg(int *p,int v) { int old=*p; *p=v; return old; }
#define cancel_delayed_work_sync(p) assert(!b.rx_lock)
#define cancel_work_sync(p) (assert(!b.rx_lock),atomic_xchg(p,0))
#define mod_delayed_work(...) ((void)0)
#define system_freezable_wq 2
#define queue_work(q,p) do { if ((q)==2) frozen++; *(p)=1; } while (0)
#define schedule_work(p) (normal++)
#define pm_wakeup_dev_event(dev,ms,hard) do { assert((ms)==50 && (hard)); wakes++; } while (0)
#define le32_to_cpu(x) (x)
static u32 get_unaligned_le32(const void *p) { u32 v; memcpy(&v,p,4); return v; }
#define min(a,b) ((a)<(b)?(a):(b))
#define complete(x) (complete_count++)
#define UCSI_ENABLE_NTFY_CONNECTOR_CHANGE 1
#define UCSI_FREEZE_CONNECTOR_WORK 4
#define EVENT_PENDING 0
#define test_and_set_bit(bit,p) atomic_xchg(p,1)
#define dev_dbg(...) ((void)0)
#define dev_warn_ratelimited(...) ((void)0)
typedef unsigned char u8;
'''
        for source, name in [(batt, 'vermeer_batt_pm_notify'), (batt, 'vermeer_batt_callback'),
                             (ucsi, 'ucsi_connector_change')]:
            i = source.index(' ' + name + '(')
            code += source[source.rindex('\n', 0, i):source.index('\n}', i)+2]
        code += r'''
int main(void) {
    struct { struct pmic_glink_hdr hdr; u32 kind; } msg={{32778,2,7},0x30};
    b.wq=1; b.service_up=true;
    vermeer_batt_callback(&msg,sizeof(msg),&b);
    assert(!wakes && b.notify_work);
    vermeer_batt_pm_notify(NULL,1,NULL);
    assert(b.pending_notify && !b.notify_work);
    vermeer_batt_pm_notify(NULL,2,NULL);
    assert(!b.pending_notify && b.notify_work);
    b.notify_work=0;
    vermeer_batt_pm_notify(NULL,1,NULL);
    msg.kind=0x32;
    vermeer_batt_callback(&msg,sizeof(msg)-1,&b);
    assert(!wakes);
    vermeer_batt_callback(&msg,sizeof(msg),&b);
    assert(wakes==1 && b.pending_notify && !b.notify_work);
    msg.hdr.opcode=b.rx_opcode=0x32; b.waiting=true;
    vermeer_batt_callback(&msg,sizeof(msg),&b);
    assert(complete_count==1 && wakes==1);
    vermeer_batt_pm_notify(NULL,2,NULL);
    assert(!b.pending_notify && b.notify_work && !b.rx_lock);
    struct ucsi_connector c={0};
    struct ucsi u={.ntfy=1,.quirks=4,.cap={1},.connector=&c};
    ucsi_connector_change(&u,0);
    ucsi_connector_change(&u,2);
    assert(!frozen && wakes==1);
    ucsi_connector_change(&u,1);
    ucsi_connector_change(&u,1);
    assert(frozen==1 && wakes==2 && !normal);
    u.quirks=u.flags=0;
    ucsi_connector_change(&u,1);
    assert(normal==1 && wakes==2);
}
'''
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / 'usb-notify'
            subprocess.run(['cc', '-Wall', '-Werror', '-x', 'c', '-', '-o', binary],
                           input=code, text=True, check=True)
            subprocess.run([binary], check=True)

    def test_dwc3_system_sleep_irq_order(self):
        usb = ROOT / 'drivers/usb/dwc3'
        core = (usb / 'core.c').read_text()
        def device_path(source, name):
            body = source.split('static int ' + name + '(', 1)[1]
            return body.split('case DWC3_GCTL_PRTCAP_DEVICE:', 1)[1].split(
                'case DWC3_GCTL_PRTCAP_HOST:', 1)[0]

        suspend = device_path(core, 'dwc3_suspend_common')
        resume = device_path(core, 'dwc3_resume_common')
        guard = suspend.split('disable_irq(dwc->irq_gadget)', 1)[0]
        for token in ('dwc3_gadget_suspend(dwc)', 'CONFIG_XIAOMI_VERMEER',
                      '!PMSG_IS_AUTO(msg)', 'dwc->gadget_driver', 'xiaomi,vermeer',
                      'qcom,sm8550-dwc3', 'DWC3_EVENT_IRQ_MASKED'):
            self.assertIn(token, guard)
        self.assertLess(suspend.index('disable_irq('), suspend.index('dwc3_core_exit('))
        self.assertIn('synchronize_irq(dwc->irq_gadget)', suspend)
        order = [resume.index(token) for token in (
            'dwc3_core_init_for_resume(', 'return ret;', 'dwc3_set_prtcap(',
            'flags &= ~DWC3_EVENT_IRQ_MASKED', 'enable_irq(', 'dwc3_gadget_resume(')]
        self.assertEqual(order, sorted(order))
        gadget = (usb / 'gadget.c').read_text()
        self.assertLess(gadget.index('free_irq(dwc->irq_gadget'),
                        gadget.index('flags &= ~DWC3_EVENT_IRQ_MASKED'))

    def test_dwc3_role_resume_failure(self):
        usb = ROOT / 'drivers/usb/dwc3'
        glue = (usb / 'dwc3-qcom.c').read_text()
        resume = glue.split('static int dwc3_qcom_pm_resume(', 1)[1].split('\n}', 1)[0]
        suspend = glue.split('static int dwc3_qcom_pm_suspend(', 1)[1].split('\n}', 1)[0]
        order = [suspend.index(token) for token in (
            'vermeer_usb_suspend(', 'pm_runtime_resume_and_get(dev)', 'pm_runtime_put_noidle(dev)',
            'dwc3_qcom_block_role(qcom, true)', 'dwc3_pm_suspend(', 'dwc3_qcom_suspend(')]
        self.assertEqual(order, sorted(order))
        order = [resume.index(token) for token in (
            '__pm_runtime_disable(dev, false)', 'dwc3_qcom_restore(qcom, wakeup, true, peripheral)',
            'WRITE_ONCE(qcom->resume_retry, !!ret)',
            'pm_runtime_set_suspended(dev)', 'pm_runtime_enable(dev)',
            'dwc3_qcom_block_role(qcom, false)')]
        self.assertEqual(order, sorted(order))
        prepare = glue.split('static int dwc3_qcom_prepare(', 1)[1].split('\n}', 1)[0]
        order = [prepare.index(token) for token in (
            'pm_runtime_barrier(dev)', 'pm_runtime_suspended(dev)',
            'dev->power.runtime_error', 'pm_runtime_set_suspended(dev)', 'dwc3_pm_prepare(dwc)')]
        self.assertEqual(order, sorted(order))
        core = (usb / 'core.c').read_text().split('static void __dwc3_set_mode(', 1)[1]
        self.assertLess(core.index('pm_runtime_put_noidle('), core.index('dwc3_otg_update('))

    def test_vermeer_dwc3_resume(self):
        src = (ROOT / 'drivers/usb/dwc3/dwc3-qcom.c').read_text()
        code = r'''
#include <assert.h>
#include <stdbool.h>
#include <string.h>
#define ARRAY_SIZE(a) (sizeof(a)/sizeof((a)[0]))
#include <errno.h>
#define DWC3_GCTL_PRTCAP_DEVICE 2
#define USB_ROLE_DEVICE 2
struct clk_bulk_data { const char *id; };
struct dwc3_qcom {
    bool vermeer, pm_suspended, is_suspended, ignore_pipe_clk;
    bool role_blocked, role_pending;
    int pending_role, current_role, num_ports, num_clocks;
    struct { int current_dr_role; } dwc;
    struct clk_bulk_data *clks;
};
enum usb_role { NONE, HOST, DEVICE };
static char events[64], fail;
static int step(char c) {
    events[strlen(events)] = c;
    return c == fail ? -5 : 0;
}
static int core_ret, attempts;
static int resume_core(void) {
    attempts++;
    return attempts == 1 ? core_ret : 0;
}
#define dwc3_pm_resume(d) resume_core()
#define dwc3_runtime_resume(d) resume_core()
#define dev_warn_ratelimited(...) ((void)0)
#define dwc3_qcom_is_host(q) ((q)->dwc.current_dr_role == HOST)
#define dwc3_qcom_disable_interrupts(q) step('d')
#define dwc3_qcom_enable_interrupts(q) step('e')
#define dwc3_qcom_interconnect_enable(q) step('I')
#define dwc3_qcom_interconnect_disable(q) step('i')
#define reset_control_assert(r) step('A')
#define usleep_range(lo,hi) assert(lo >= 1000 && hi >= lo)
#define reset_control_deassert(r) step('R')
#define clk_bulk_prepare_enable(n,c) step('C')
#define dwc3_qcom_select_utmi_clk(q) step('U')
#define dwc3_qcom_vbus_override_enable(q,on) step((on) ? 'V' : 'v')
#define dwc3_qcom_setbits(...) step('S')
#define dev_warn(...) assert(0)
#define mutex_lock(l) ((void)0)
#define mutex_unlock(l) ((void)0)
#define lockdep_assert_held(l) ((void)0)
'''
        code += functions('usb-session.c', 'void vermeer_usb_order_clocks(', 'static bool vermeer_usb_online(')
        for name in ('resume', 'restore', 'block_role', 'defer_role'):
            index = src.index(' dwc3_qcom_' + name + '(')
            code += src[src.rindex('\nstatic ', 0, index):src.index('\n}', index)+2]
        code += r'''
int main(void) {
    struct clk_bulk_data clocks[] = {
        {"cfg_noc"}, {"core"}, {"iface"}, {"sleep"}, {"mock_utmi"}, {"xo"}
    };
    struct dwc3_qcom q = {.vermeer=true, .pm_suspended=true, .dwc={DEVICE},
        .num_ports=1, .ignore_pipe_clk=true, .current_role=DEVICE,
        .clks=clocks, .num_clocks=6};
    vermeer_usb_order_clocks(q.clks, q.num_clocks);
    const char *expected[] = {"xo","sleep","cfg_noc","core","mock_utmi","iface"};
    for (int i=0; i<6; i++) assert(!strcmp(clocks[i].id, expected[i]));
    const char *logs[] = {"I","IAi","IARi","IARCi","IARCUVS","ICUVS","dICUS","ICUVS"};
    for (int i=0; i<8; i++) {
        memset(events, 0, sizeof(events));
        fail = i < 4 ? "IARC"[i] : 0;
        q.is_suspended = true;
        q.pm_suspended = i != 5;
        q.vermeer = i != 7;
        q.current_role = q.dwc.current_dr_role = i == 6 ? HOST : DEVICE;
        assert(dwc3_qcom_resume(&q, true) == (fail ? -5 : 0));
        assert(q.is_suspended == !!fail);
        assert(!strcmp(events, logs[i]));
    }
    memset(events, 0, sizeof(events));
    q.vermeer = true;
    q.pm_suspended = q.is_suspended = true;
    core_ret = -ETIMEDOUT;
    assert(!dwc3_qcom_restore(&q, false, true, true));
    assert(attempts == 2 && !strcmp(events,"IARCUVS"));
    attempts=0;
    assert(dwc3_qcom_restore(&q,false,false,false)==-ETIMEDOUT && attempts==1);
    attempts=0;
    core_ret=-EINVAL;
    assert(dwc3_qcom_restore(&q,false,true,true)==-EINVAL && attempts==1);
    memset(events, 0, sizeof(events));
    dwc3_qcom_block_role(&q, true);
    assert(dwc3_qcom_defer_role(&q, HOST));
    assert(dwc3_qcom_defer_role(&q, DEVICE));
    assert(!events[0]);
    dwc3_qcom_block_role(&q, false);
    assert(!strcmp(events, "V") && !q.role_pending && !q.role_blocked);
}
'''
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / 'usb-resume'
            subprocess.run(['cc', '-Wall', '-Werror', '-x', 'c', '-', '-o', binary],
                           input=code, text=True, check=True)
            subprocess.run([binary], check=True)

    def test_dwc3_boot_clocks(self):
        src = (ROOT / 'drivers/platform/xiaomi/vermeer/gcc.c').read_text()
        code = r'''
#include <assert.h>
#include <stdbool.h>
#include <string.h>
#include <dt-bindings/clock/qcom,sm8550-gcc.h>
#define ARRAY_SIZE(a) (sizeof(a)/sizeof(*(a)))
#define IS_BUILTIN(c) (c)
#define IS_ENABLED(c) (c)
#define CLK_DONT_HOLD_STATE 8
static bool CONFIG_XIAOMI_VERMEER, CONFIG_USB_DWC3_QCOM;
static bool CONFIG_USB_DWC3_DUAL_ROLE, CONFIG_USB_ROLE_SWITCH;
struct device_node { int refs; };
struct of_phandle_args { struct device_node *np; int args_count; unsigned args[1]; };
#define set_bit(id, bits) ((bits)[id] = 1)
static unsigned long handoff[512];
static struct device_node usb, gcc;
static int fail;
static const char *role;
#define of_machine_is_compatible(x) (fail != 1)
#define of_device_is_available(x) (fail != 2)
#define of_device_is_compatible(x,y) (fail != 3)
#define of_property_read_bool(x,y) (fail != 4 && !strcmp(y, "usb-role-switch"))
#define of_node_put(n) (--(n)->refs)
static struct device_node *of_find_node_by_path(const char *path) {
    assert(!strcmp(path, "/soc/usb@a600000"));
    usb.refs++;
    return &usb;
}
static int of_property_match_string(struct device_node *n, const char *prop, const char *val) {
    const char *names[] = {"cfg_noc", "core", "iface", "sleep", "mock_utmi", "xo"};
    if (!strcmp(prop, "dr_mode")) return strcmp(val, role) ? -1 : 0;
    if (!strcmp(prop, "maximum-speed")) return fail == 5 ? -1 : strcmp(val, "high-speed");
    if (!strcmp(prop, "role-switch-default-mode"))
        return fail == 6 ? -1 : strcmp(val, "peripheral");
    assert(!strcmp(prop, "clock-names"));
    for (int i=0; i<6; i++) if (!strcmp(names[i], val)) return i;
    return -1;
}
static int of_parse_phandle_with_args(struct device_node *n, const char *a,
                                     const char *b, int i, struct of_phandle_args *out) {
    unsigned ids[] = {11,156,3,161,158,0};
    if (fail == 7 && i == 4) return -1;
    out->np = fail == 8 ? &usb : &gcc;
    out->np->refs++;
    out->args_count = fail == 9 ? 0 : 1;
    out->args[0] = ids[i] + (fail == 10 && i == 4);
    return 0;
}
'''
        code += src[src.index('static bool gcc_vermeer_dwc3_role('):
                    src.index('static void gcc_vermeer_uart_handoff(')]
        code += r'''
int main(void) {
    const char *modes[] = {"otg", "host", "peripheral"};
    for (int bits=0; bits<16; bits++)
    for (int m=0; m<3; m++)
    for (fail=0; fail<=10; fail++) {
        CONFIG_XIAOMI_VERMEER = bits & 1;
        CONFIG_USB_DWC3_QCOM = bits & 2;
        CONFIG_USB_DWC3_DUAL_ROLE = bits & 4;
        CONFIG_USB_ROLE_SWITCH = bits & 8;
        role = modes[m];
        bool allow = (m == 0 && bits == 15 && !fail) ||
                     (m == 2 && (bits & 3) == 3 && (!fail || fail == 4 || fail == 6));
        memset(handoff, 0, sizeof(handoff));
        gcc_vermeer_dwc3_handoff(&gcc, handoff);
        for (int i=0; i<512; i++)
            assert(handoff[i] == (allow && (i == GCC_CFG_NOC_USB3_PRIM_AXI_CLK ||
                i == GCC_USB30_PRIM_MASTER_CLK || i == GCC_AGGRE_USB3_PRIM_AXI_CLK ||
                i == GCC_USB30_PRIM_MOCK_UTMI_CLK)));
        assert(!usb.refs && !gcc.refs);
    }
}
'''
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / 'usb-clocks'
            subprocess.run(['cc', '-Wall', '-Werror', '-I', ROOT / 'include',
                            '-x', 'c', '-', '-o', binary], input=code, text=True, check=True)
            subprocess.run([binary], check=True)

    def test_vermeer_halted_boot_votes(self):
        code = r'''
#include <assert.h>
#include <stdbool.h>
typedef unsigned int u32;
#define CBCR_CLK_OFF (1U << 31)
#define CBCR_CLOCK_ENABLE 1U
#define CBCR_NOC_FSM_STATUS (7U << 28)
#define FSM_STATUS_ON 2U
#define CLK_DONT_HOLD_STATE (1U << 14)
#define FIELD_GET(mask, value) (((value) & (mask)) >> 28)
static bool board, enabled;
#define IS_ENABLED(opt) enabled
#define of_machine_is_compatible(name) board
struct clk_branch { u32 halt_reg; };
struct clk_init_data { u32 flags; };
struct regmap { u32 value; int error; };
static int regmap_read(struct regmap *map, u32 reg, u32 *val)
{
    assert(reg == 0x913c);
    *val = map->value;
    return map->error;
}
'''
        source = (ROOT / 'drivers/platform/xiaomi/vermeer/clk-boot.h').read_text()
        code += source[source.index('static inline void'):source.index('static inline void vermeer_boot_branch')]
        code += r'''
int main(void)
{
    struct clk_branch branch = {0x913c};
    struct clk_init_data init = {4};
    struct regmap map = {0};
    for (int bits = 0; bits < 64; bits++) {
        board = bits & 1;
        enabled = bits & 2;
        map.value = (bits & 4 ? CBCR_CLK_OFF : 0) | (bits & 8 ? 1 : 0) |
                    (bits & 16 ? FSM_STATUS_ON << 28 : 0);
        map.error = bits & 32;
        init.flags = 4;
        vermeer_branch_boot_state(&map, &branch, &init);
        assert(init.flags == (bits == 15 ? 4 | CLK_DONT_HOLD_STATE : 4));
    }
}
'''
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / 'branches'
            subprocess.run(['cc', '-Wall', '-Werror', '-x', 'c', '-', '-o', binary],
                           input=code, text=True, check=True)
            subprocess.run([binary], check=True)

    def test_cld_lifecycle(self):
        code = r'''
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
typedef unsigned int u32;
struct ufs_hba {
    struct { int wmanufacturerid, wspecversion; } dev_info;
    struct { struct { unsigned long cnt; } event[1]; } ufs_stats;
    int host_sem;
};
static struct ufs_hba *cld_host;
static unsigned long cld_deadline, cld_resets, jiffies;
static int cld_error, rpm, holds, ahit, pending, fail_start, fail_stop;
static bool cld_suspended;
static u32 level, active;
#define UFS_VENDOR_SKHYNIX 1
#define UFS_EVT_HOST_RESET 0
#define HZ 100
#define UPIU_QUERY_OPCODE_READ_ATTR 3
#define UPIU_QUERY_OPCODE_WRITE_ATTR 4
#define READ_ONCE(v) (v)
#define up(p) assert(--*(p) == 0)
#define down(p) assert(++*(p) == 1)
#define guard(lock) (void)
static int cld_lock;
#define lockdep_assert_held(lock) ((void)(lock))
#define ufshcd_is_user_access_allowed(hba) true
#define ufshcd_is_auto_hibern8_supported(hba) true
#define ufshcd_ahit_disable(hba) (ahit++)
#define ufshcd_ahit_enable(hba) (ahit--)
#define ufshcd_writel(hba, value, reg) assert(!value)
#define ufshcd_hold(hba) (holds++)
#define ufshcd_release(hba) (holds--)
#define mod_delayed_work(q, w, t) (pending = 1)
#define cancel_delayed_work(w) (pending = 0)
#define time_after_eq(a,b) ((a) >= (b))
struct work_struct;
static int query_begin(struct ufs_hba *h) { down(&h->host_sem); rpm++; return 0; }
static void query_end(struct ufs_hba *h) { up(&h->host_sem); rpm--; }
static int ufshcd_query_attr(struct ufs_hba *h, int op, int id, int i, int s, u32 *v)
{
    assert(h->host_sem && rpm == 1);
    if (op == 3) { *v = id == 0x13 ? level : active; return 0; }
    assert(op == 4 && id == 0x12 && holds && ahit);
    active = *v;
    return *v ? fail_start : fail_stop;
}
'''
        code += functions('mi_memory.c', 'static int cld_progress(', 'static void cld_poll(')
        code += functions('mi_memory.c', 'static int cld_stop_locked(', 'static ssize_t trigger_show(')
        code += r'''
#define idle() assert(!cld_host && !rpm && !holds && !ahit && !pending && !h.host_sem)
int main(void)
{
    struct ufs_hba h = { .dev_info = {1, 0x400} };
    assert(!cld_start_locked(&h)); idle();
    level = 3;
    assert(cld_start_locked(&h) == -EPROTO); idle();
    level = 1; fail_start = -EIO;
    assert(cld_start_locked(&h) == -EIO && !active); idle();
    fail_start = 0;
    assert(!cld_start_locked(&h) && active && pending);
    assert(cld_start_locked(&h) == -EBUSY);
    cld_poll(NULL); assert(active && pending && rpm == 1);
    level = 0; cld_poll(NULL); idle(); assert(!active && !cld_error);
    level = 2; assert(!cld_start_locked(&h));
    jiffies = cld_deadline; cld_poll(NULL); idle(); assert(cld_error == -ETIMEDOUT);
    assert(!cld_start_locked(&h)); h.ufs_stats.event[0].cnt++;
    cld_poll(NULL); idle(); assert(cld_error == -ECONNRESET);
    assert(!cld_start_locked(&h)); fail_stop = -EIO;
    assert(cld_stop_locked(-ENODEV) == -EIO && cld_error == -EIO); idle();
    cld_suspended = true; assert(cld_start_locked(&h) == -EBUSY); idle();
}
'''
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / 'cld-lifecycle'
            subprocess.run(['cc', '-Wall', '-Werror', '-x', 'c', '-', '-o', binary],
                           input=code, text=True, check=True)
            subprocess.run([binary], check=True)

    def test_hynix_cld_status(self):
        code = r'''
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
typedef unsigned int u32;
'''
        code += functions('mi_memory.c', 'static int hynix_cld_value(', 'static ssize_t cld_show(')
        code += r'''
int main(void)
{
    for (int i = 0; i < 3; i++) {
        assert(hynix_cld_value(i, false) == i + 1);
        assert(hynix_cld_value(i, true) == (i ? 2 : 1));
    }
    assert(hynix_cld_value(3, true) == -EPROTO);
    assert(hynix_cld_value(~0U, false) == -EPROTO);
}
'''
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / 'cld'
            subprocess.run(['cc', '-Wall', '-Werror', '-x', 'c', '-', '-o', binary],
                           input=code, text=True, check=True)
            subprocess.run([binary], check=True)

    def test_frame_wake_chain(self):
        code = r'''
#include <assert.h>
#include <stdint.h>
#include <sys/types.h>
typedef uint64_t u64;
#define MAX_VIPS 8
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define min(a, b) ((a) < (b) ? (a) : (b))
'''
        code += functions('migt.c', 'struct wake_member {', 'static unsigned int members,')
        code += 'static unsigned int members;\n'
        code += functions('migt.c', 'static int find_member(', 'static void frame_waking(')
        code += r'''
int main(void)
{
    members = 1;
    chain[0] = (struct wake_member){1, 10, 0};
    follow_wake(1, 11, 2, 20, 8);
    follow_wake(1, 10, 2, 20, 1);
    assert(members == 1);
    follow_wake(1, 10, 2, 20, 8);
    follow_wake(2, 20, 3, 30, 8);
    follow_wake(3, 30, 4, 40, 8);
    follow_wake(4, 40, 5, 50, 8);
    assert(members == 4 && chain[3].depth == 3);
    follow_wake(2, 20, 1, 10, 8);
    follow_wake(1, 10, 4, 40, 8);
    assert(chain[0].depth == 0 && chain[3].depth == 1 && members == 4);
    assert(find_member(2, 21) < 0);
    for (int i = 5; i < 100; i++)
        follow_wake(4, 40, i, 10 * i, 999);
    assert(members == MAX_VIPS && find_member(8, 80) == 7);
    members = 0;
    follow_wake(1, 10, 9, 90, 8);
    assert(!members);
}
'''
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / 'chain'
            subprocess.run(['cc', '-Wall', '-Werror', '-x', 'c', '-', '-o', binary],
                           input=code, text=True, check=True)
            subprocess.run([binary], check=True)

    def test_frequency_watchdog(self):
        code = r'''
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>
#include <limits.h>
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define PM_QOS_DEFAULT_VALUE -1
#define FREQ_QOS_MIN 1
#define FREQ_QOS_MAX 2
#define FREQ_QOS_MIN_DEFAULT_VALUE 0
#define FREQ_QOS_MAX_DEFAULT_VALUE INT_MAX
static unsigned int dropped;
'''
        code += functions('mi_freqwdg.c', 'struct vote {', 'static DEFINE_SPINLOCK')
        code += functions('mi_freqwdg.c', 'static void track_vote(', 'static void update_vote(')
        code += r'''
int main(void)
{
    for (int i = 1; i <= 128; i++)
        track_vote(i, FREQ_QOS_MIN, 100, 1, 42);
    track_vote(129, FREQ_QOS_MAX, 200, 2, 43);
    assert(dropped == 1 && votes[127].key == 128);
    track_vote(1, FREQ_QOS_MIN, 0, 3, 42);
    votes[1].expired = true;
    track_vote(2, FREQ_QOS_MAX, 300, 4, 44);
    assert(!votes[0].key && votes[1].value == 300 && !votes[1].expired);
    assert(votes[1].pid == 44 && votes[1].since == 4);
    track_vote(2, FREQ_QOS_MAX, INT_MAX, 5, 44);
    assert(!votes[1].key);
    track_vote(129, FREQ_QOS_MAX, 200, 6, 43);
    assert(votes[0].key == 129);
    track_vote(129, FREQ_QOS_MAX, -1, 7, 43);
    assert(!votes[0].key);
}
'''
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / 'votes'
            subprocess.run(['cc', '-Wall', '-Werror', '-x', 'c', '-', '-o', binary],
                           input=code, text=True, check=True)
            subprocess.run([binary], check=True)

    def test_binder_delay(self):
        code = r'''
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
typedef uint64_t u64;
typedef uint32_t u32;
typedef int32_t s32;
#define static_assert _Static_assert
'''
        code += functions('mi_log.c', 'struct mi_delay_info {', 'static void mi_delay_snapshot')
        code += functions('mi_log.c', 'struct mi_binder_info {', '/* A collision')
        code += functions('mi_log.c', 'static void mi_complete(', 'static void mi_end(')
        code += r'''
int main(void)
{
    struct mi_slot slot = { .transaction = 19, .info = {
        .caller = 4, .tid = 8, .blkio = 1, .swapin = 2, .freepages = 3,
        .runtime = 4, .run_delay = 5, .voluntary = 6, .involuntary = 7 } };
    struct mi_delay_info after = {3, 2, 4, 6, 8, 10, 12, 14};
    mi_complete(&slot, 18, 4, 8, &after);
    mi_complete(&slot, 19, 5, 8, &after);
    mi_complete(&slot, 19, 4, 9, &after);
    assert(!slot.info.state);
    mi_complete(&slot, 19, 4, 8, &after);
    after.cpu_runtime++;
    mi_complete(&slot, 19, 4, 8, &after);
    assert(slot.info.state == 1 && slot.info.runtime == 4 && !slot.info.reserved);
    assert(slot.info.blkio == 1 && slot.info.swapin == 2 && slot.info.freepages == 3);
    assert(slot.info.run_delay == 5 && slot.info.voluntary == 6 && slot.info.involuntary == 7);
    assert(offsetof(struct mi_binder_info, blkio) == 40 && !slot.info.full);
}
'''
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / 'binder'
            subprocess.run(['cc', '-Wall', '-Werror', '-x', 'c', '-', '-o', binary],
                           input=code, text=True, check=True)
            subprocess.run([binary], check=True)

    def test_delay_snapshot(self):
        code = r'''
#include <assert.h>
#include <stdint.h>
#include <string.h>
typedef uint64_t u64;
#define static_assert _Static_assert
#define guard(type) (void)
struct task_delay_info { int lock; u64 blkio_delay, swapin_delay, freepages_delay; };
#define READ_ONCE(a) (a)
static struct task_struct {
    struct task_delay_info *delays;
    struct { u64 sum_exec_runtime; } se;
    struct { u64 run_delay; } sched_info;
    u64 nvcsw, nivcsw;
} task = { 0, {44}, {55}, 66, 77 };
#define current (&task)
'''
        code += functions('mi_log.c', 'struct mi_delay_info {', 'static ssize_t mi_delay_read')
        code += r'''
int main(void)
{
    struct mi_delay_info info = {};
    struct task_delay_info d = {0, 11, 22, 33};
    u64 expected[] = {3, 0, 0, 0, 44, 0, 66, 77};
#ifdef CONFIG_SCHED_INFO
    expected[5] = 55;
#endif
    mi_delay_snapshot(&info, current);
    assert(!memcmp(&info, expected, 64));
    task.delays = &d;
#ifdef CONFIG_TASK_DELAY_ACCT
    expected[1] = 11;
    expected[2] = 22;
    expected[3] = 33;
#endif
    mi_delay_snapshot(&info, current);
    assert(!memcmp(&info, expected, 64));
}
'''
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / 'delay'
            for flags in ([], ['-DCONFIG_TASK_DELAY_ACCT', '-DCONFIG_SCHED_INFO']):
                subprocess.run(['cc', '-Wall', '-Werror', *flags, '-x', 'c', '-', '-o', binary],
                               input=code, text=True, check=True)
                subprocess.run([binary], check=True)

    @unittest.skipUnless(shutil.which('fdtget'), 'requires device-tree tools')
    def test_expert_packets(self):
        tree = ROOT / 'vermeer-assets/vermeer.dtb'
        node = '/soc/geniqup@ac0000/spi@a90000/touchscreen@0'
        raw = subprocess.check_output(['fdtget', '-t', 'u', tree, node,
                                       'goodix,touch-expert-array'], text=True)
        presets = list(map(int, raw.split()))
        self.assertEqual(presets, [2, 3, 2, 2, 4, 3, 3, 2, 3, 3, 4, 2])
        code = r'''
#include <assert.h>
#include <stdbool.h>
#include <errno.h>
typedef int s32;
typedef unsigned int u32;
typedef unsigned char u8;
struct goodix_berlin_core { s32 xt_mode_cur[9]; bool expert_valid; u32 expert[12]; int (*command)(struct goodix_berlin_core *, u8, u8, u8, u8); };
static int first_byte, second_byte;
static int goodix_cmd(struct goodix_berlin_core *cd, u8 cmd, u8 a, u8 b, u8 len)
{
    assert(cmd == 0x17 && len == 6);
    first_byte = a;
    second_byte = b;
    return 0;
}
'''
        source = (ROOT / 'drivers/platform/xiaomi/vermeer/gt9916.c').read_text()
        code += source[source.index('int vermeer_touch_game('):source.index('static int game_max(')]
        code += r'''
int main(void)
{
    struct goodix_berlin_core cd = { {1,0,1,2,3,4,0,2,3}, true, {PRESETS}, goodix_cmd };
    int expected[] = {0x119c, 0x1392, 0x239a, 0x1ba2};
    for (int i = 0; i <= 3; i++) {
        cd.xt_mode_cur[6] = i;
        assert(!vermeer_touch_game(&cd));
        assert((first_byte << 8 | second_byte) == (expected[i] | 0x8000));
    }
    cd.xt_mode_cur[6] = 4;
    assert(vermeer_touch_game(&cd) == -EINVAL);
    cd.xt_mode_cur[6] = 1;
    cd.expert_valid = false;
    assert(vermeer_touch_game(&cd) == -EINVAL);
}
'''.replace('PRESETS', ','.join(map(str, presets)))
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / 'expert'
            subprocess.run(['cc', '-Wall', '-Werror', '-x', 'c', '-', '-o', binary],
                           input=code, text=True, check=True)
            subprocess.run([binary], check=True)

    def test_touch_restore(self):
        source = (ROOT / 'drivers/input/touchscreen/goodix_berlin_internal.h').read_text() + (ROOT / 'drivers/input/touchscreen/goodix_berlin_core.c').read_text()
        code = r'''
#include <assert.h>
#include <stdbool.h>
static bool enabled, board, controller;
static int direct, palm, game, rate;
#define IS_ENABLED(option) enabled
#define IS_BUILTIN(option) 1
#define of_machine_is_compatible(name) board
#define of_device_is_compatible(node, name) controller
#define dev_warn(...) ((void)0)
struct goodix_berlin_core { bool palm_enabled; int xt_mode_cur[1]; bool high_rate; };
#define goodix_berlin_disable_thp(cd, flag) (direct++)
#define goodix_cmd(cd, cmd, a, b, len) ((cmd) == 0x70 ? palm++ : (assert((cmd) == 0xc1), rate++), 0)
#define vermeer_touch_game(cd) (game++, 0)
'''
        for start, end in [('static inline bool vermeer_gt9916(', 'static inline void palm_report('),
                           ('static void goodix_restore_modes(struct goodix_berlin_core *cd)\n{',
                            'static int goodix_berlin_request_handle_reset(')]:
            first = source.index(start)
            code += source[first:source.index(end, first)]
        code += r'''
int main(void)
{
    struct goodix_berlin_core cd = { true, {1}, true };
    for (int bits = 0; bits < 8; bits++) {
        enabled = bits & 1;
        board = bits & 2;
        controller = bits & 4;
        goodix_restore_modes(&cd);
        assert(direct == (bits == 7));
        assert(palm == (bits == 7) && game == (bits == 7) && rate == (bits == 7));
    }
    cd.high_rate = cd.palm_enabled = false;
    cd.xt_mode_cur[0] = 0;
    goodix_restore_modes(&cd);
    assert(direct == 2 && palm == 1 && game == 1 && rate == 1);
}
'''
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / 'touch'
            subprocess.run(['cc', '-Wall', '-Werror', '-x', 'c', '-', '-o', binary],
                           input=code, text=True, check=True)
            subprocess.run([binary], check=True)

    @unittest.skipUnless(shutil.which('dtc') and shutil.which('fdtget'), 'requires device-tree tools')
    def test_ipa_and_cvp_dma_pools(self):
        tree = ROOT / 'vermeer-assets/vermeer.dtb'
        ipa = '/soc/qcom,ipa@3e00000'

        def cells(node, key):
            raw = subprocess.check_output(['fdtget', '-t', 'u', tree, node, key], text=True)
            return list(map(int, raw.split()))

        cvp = '/soc/qcom,cvp@ab00000'
        self.assertEqual(cells(cvp, '#address-cells'), [1])
        self.assertEqual(cells(cvp, '#size-cells'), [1])
        for child in ('cvp_secure_pixel_cb', 'cvp_secure_nonpixel_cb', 'cvp_non_secure_cb'):
            self.assertEqual(len(cells(f'{cvp}/{child}', 'qcom,iommu-dma-addr-pool')), 2)
        self.assertEqual(cells(ipa, '#address-cells'), [1])
        self.assertEqual(cells(ipa, '#size-cells'), [1])
        for child in ('ipa_smmu_ap', 'ipa_smmu_uc'):
            self.assertEqual(cells(f'{ipa}/{child}', 'qcom,iommu-dma-addr-pool'),
                             [0x20000000, 0x20000000])

    @unittest.skipUnless(shutil.which('dtc') and shutil.which('fdtget'), 'requires device-tree tools')
    def test_ir_spi_bus(self):
        tree = ROOT / 'vermeer-assets/vermeer.dtb'
        bus = '/soc/geniqup@8c0000/spi@884000'

        def read(node, key, fmt='s'):
            return subprocess.check_output(['fdtget', '-t', fmt, tree, node, key],
                                           text=True).strip()

        self.assertEqual(read(bus, 'status'), 'okay')
        self.assertEqual(read(bus.replace('spi@', 'i2c@'), 'status'), 'disabled')
        self.assertEqual(read(bus + '/ir-spi@0', 'compatible'), 'xiaomi,vermeer-ir')
        self.assertEqual(read(bus + '/ir-spi@0', 'spi-max-frequency', 'u'), '19200000')
        self.assertEqual(read(bus + '/ir-spi@0', 'reg', 'u'), '0')
        for src in [tree, tree.with_suffix('.dts')]:
            blob = subprocess.check_output(['dtc', '-q', '-s', '-I', src.suffix[1:],
                                            '-O', 'dtb', src])
            if src == tree:
                packed = blob
            else:
                self.assertEqual(packed, blob)

    def test_iorap_hot_budget(self):
        code = r'''
#include <assert.h>
#include <stdbool.h>
#include <string.h>
#include <sys/types.h>
#define PAGE_SIZE 4096UL
#define MAX_PAGES 65536
#define MAX_RANGES 4096
#define SZ_32M (32UL << 20)
#define IS_ERR(path) ((path) == (void *)-1)
#define IS_ERR_OR_NULL(p) (!(p) || IS_ERR(p))
#define str_has_prefix(s, p) (!strncmp(s, p, strlen(p)))
#define sizeof_field(t, f) 256
#define VM_SPECIAL 1
#define VM_HUGETLB 2
#define VM_WRITE 4
#define S_ISREG(m) (m)
#define file_inode(f) (f)
#define i_size_read(f) ((f)->size)
#define d_path(p, b, n) ((void)(b), *(p))
#define min(a, b) ((a) < (b) ? (a) : (b))
struct file { const char *f_path; loff_t size; int i_mode; };
struct vm_area_struct { struct file *vm_file; unsigned long vm_start, vm_end, vm_flags; };
static struct vm_area_struct areas[4];
#define VMA_ITERATOR(i, m, start) int i = start
#define for_each_vma(i, v) for (; i < 4 && ((v) = &areas[i]); i++)
struct mm_walk_ops { int pmd_entry, walk_lock; };
enum { hot_pmd, PGWALK_RDLOCK };
static struct task_struct { int uid; } task_stub = { 10123 };
static struct mm_struct { int unused; } mm_stub;
static struct { int pid, uid; } target = { 12, 10123 };
static struct { int hot_target_miss, hot_mm_unavailable, hot_lock_busy,
                    hot_filtered, hot_walks, hot_errors; } stats;
static int nr_ranges, unavailable, busy, error;
#define find_get_task_by_vpid(p) (&task_stub)
#define __kuid_val(v) (v)
#define task_uid(t) ((t)->uid)
#define put_task_struct(t) ((void)0)
#define mm_access(t, flags) (unavailable ? NULL : &mm_stub)
#define mmap_read_trylock(m) (!busy)
#define mmap_read_unlock(m) ((void)0)
#define mmput(m) ((void)0)
#define cond_resched() ((void)0)
static int walk_page_range_vma(struct vm_area_struct *area, unsigned long first,
                               unsigned long end, const struct mm_walk_ops *ops, void *p)
{
    assert(area == &areas[2] && end - first == SZ_32M);
    return error;
}
'''
        code += functions('iorap.c', 'static bool profile_file(', 'static int save_profile(')
        code += functions('iorap.c', 'static void sample_hot_pages(', 'static int stop_sampling(')
        code += r'''
int main(void)
{
    struct file files[] = {
        { "/data/user/0/private", SZ_32M, 1 },
        { "/system/large", MAX_PAGES * PAGE_SIZE + 1, 1 },
        { "/data/app/test/base.apk", 2 * SZ_32M, 1 },
        { "/apex/test", SZ_32M, 1 },
    };
    for (int i = 0; i < 4; i++)
        areas[i] = (struct vm_area_struct){ &files[i], 0, files[i].size, 0 };
    assert(!profile_file((void *)-1, 1) && !profile_file("/system/a", 0));
    assert(!profile_file("/data/app2/a", 1));
    assert(profile_file("/product/a", MAX_PAGES * PAGE_SIZE));
    target.uid++;
    sample_hot_pages();
    target.uid--;
    unavailable = 1;
    sample_hot_pages();
    unavailable = 0;
    busy = 1;
    sample_hot_pages();
    assert(stats.hot_target_miss == 1 && stats.hot_mm_unavailable == 1);
    assert(stats.hot_lock_busy == 1 && !stats.hot_walks);
    busy = 0;
    sample_hot_pages();
    assert(stats.hot_walks == 1 && stats.hot_filtered == 2);
    error = -1;
    sample_hot_pages();
    assert(stats.hot_walks == 1 && stats.hot_errors == 1);
}
'''
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / 'hot'
            subprocess.run(['cc', '-Wall', '-Werror', '-x', 'c', '-', '-o', binary],
                           input=code, text=True, check=True)
            subprocess.run([binary], check=True)

    def test_iorap_daemon_probe(self):
        code = r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
struct seq_file { char text[128]; };
#define seq_printf(m, ...) sprintf((m)->text + strlen((m)->text), __VA_ARGS__)
#define guard(type) (void)
static int control, samples, cache[16];
#define MAX_PROFILES 16
'''
        code += functions('iorap.c', '#define IORAP_VERSION', '#define LB_CMD')
        code += functions('iorap.c', 'static int collect_show(', 'static int stats_show(')
        code += r'''
int main(void)
{
    struct seq_file m = {};
    unsigned major, minor, patch;
    assert(!collect_show(&m, NULL));
    assert(sscanf(m.text, "iorap version: %u.%u.%u", &major, &minor, &patch) == 3);
    assert(major == 3 && !minor && !patch);
    assert(!strcmp(strchr(m.text, '\n'), "\ncollecting=0 profiles=0\n"));
}
'''
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / 'probe'
            subprocess.run(['cc', '-Wall', '-Werror', '-x', 'c', '-', '-o', binary],
                           input=code, text=True, check=True)
            subprocess.run([binary], check=True)

    def test_iorap_v3_wire(self):
        code = r'''
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int32_t s32;
typedef uint64_t u64;
struct timespec64 { int64_t tv_sec, tv_nsec; };
#define ALIGN(v, n) (((v) + (n) - 1) & ~((n) - 1))
#define kvzalloc(n, flags) calloc(1, n)
#define struct_size(p, field, n) (sizeof(*(p)) + sizeof(*(p)->field) * (n))
'''
        code += functions('iorap.c', 'struct launch {', 'struct sample {')
        code += r'''
int main(void)
{
    assert(!timed_cache[0]);
    struct profile *p = calloc(1, sizeof(*p) + 2 * (sizeof(struct record) + 8));
    struct record *a = (void *)p->records;
    struct record *b = (void *)a + sizeof(*a) + 8;
    int map[] = {0, -1, 1};
    p->count = 2;
    p->app.uid = 10234;
    a->words = b->words = 1;
    a->mtime.tv_sec = 123;
    b->mtime.tv_sec = 456;
    strcpy(a->path, "/system/a");
    strcpy(b->path, "/product/b");
    timeline = calloc(MAX_RANGES, sizeof(*timeline));
    remember_range(2, 5, 6);
    remember_range(2, 6, 8);
    remember_range(1, 0, 1);
    remember_range(0, 1, 4);
    struct timed_profile *v = pack_timeline(p, map);
    assert(sizeof(*v) == 304 && offsetof(struct timed_profile, size) == 272);
    assert(v->format == 1 && v->files == 2 && v->ranges == 2);
    assert(v->app.uid == 10234 && v->mtime_bytes == 8 && v->path_bytes == 24);
    assert(!memcmp(v->data, (uint32_t[]){123,456}, 8));
    assert(!memcmp(v->data + 8, "/system/a\0/product/b\0", 22));
    struct page_range *r = (void *)(v->data + 32);
    assert(v->size == 304 + 32 + 24);
    assert(r[0].index == 1 && r[0].first == 5 && r[0].end == 8);
    assert(r[1].index == 0 && r[1].first == 1 && r[1].end == 4);
    for (int i = 0; i < MAX_RANGES; i++) remember_range(0, 1, 2);
    assert(nr_ranges == MAX_RANGES);
    free(timeline);
    free(p);
    free(v);
}
'''
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / 'timeline'
            subprocess.run(['cc', '-std=gnu11', '-Wall', '-Werror', '-O2', '-x', 'c',
                            '-', '-o', binary], input=code, text=True, check=True)
            subprocess.run([binary], check=True)

    def test_thermal_migt_and_millet(self):
        code = r'''
#include <assert.h>
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
typedef uint32_t u32;
#define U32_MAX UINT32_MAX
#define S32_MAX INT_MAX
#define ARRAY_SIZE(x) (sizeof(x) / sizeof(*(x)))
#define guard(x) (void)
#define scoped_guard(x, y) if (1)
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x, y) ((x) = (y))
#define cpu_to_le32(x) (x)
#define atomic64_inc(x) (++*(x))
#define VERMEER_MILLET_MIN_APP_UID 10000
#define VERMEER_MILLET_MODULE_PKG 5
#define VERMEER_MILLET_MSG_REPORT 2
static u32 packet_port = 33, packet_uids[128], packet_count, packet_sent;
static int packet_lock, limit_lock;
struct vermeer_millet_report { u32 module, route, msg, target_uid, packet_uid; };
static bool millet_send_user(u32 port, const struct vermeer_millet_report *r)
{
    assert(port == 33 && r->target_uid == 10010 && r->packet_uid == 10010);
    assert(r->module == 5 && r->route == 5 && r->msg == 2);
    return true;
}
#define nr_cpu_ids 8
#define cpu_present(i) ((i) < 8)
#define for_each_present_cpu(i) for ((i) = 0; (i) < 8; (i)++)
#define min_t(t, x, y) ((t)(x) < (t)(y) ? (x) : (y))
#define __free(x) __attribute__((cleanup(drop_copy)))
static void drop_copy(char **s) { free(*s); }
#define kstrdup(buf, flags) strdup(buf)
struct device;
struct device_attribute;
static int caps[8];
#define freq_qos_request_active(r) (*(r) >= 0)
#define freq_qos_update_request(r, v) (*(r) = (v), 1)
static char *skip_spaces(char *p) { while (isspace(*p)) p++; return p; }
static char *strim(char *p)
{
    char *end = p + strlen(p);
    while (end > p && isspace(end[-1])) *--end = 0;
    return skip_spaces(p);
}
static int kstrtouint(char *s, int base, unsigned int *out)
{
    char *end;
    unsigned long v = strtoul(s, &end, base);
    if (s == end || *s == '-' || *end || v > UINT_MAX) return -EINVAL;
    *out = v;
    return 0;
}
'''
        code += r'''
#define RECLAIM_MAX_PAGES 65536UL
#define min(x, y) ((x) < (y) ? (x) : (y))
struct mem_cgroup;
static int reclaim_lock;
static unsigned long requested, last_reclaimed;
#define mutex_trylock(lock) (!*(lock))
#define mutex_unlock(lock) ((void)(lock))
#define atomic_long_set(p, v) (*(p) = (v))
#define try_to_free_mem_cgroup_pages(cg, n, gfp, opts, sw) (requested = (n), 23UL)
'''
        code += functions('perf_helper.c', 'static int reclaim_pages_once(', 'static ssize_t reclaim_once(')
        code += r'''
typedef uint64_t u64;
#define div_u64(a, b) ((a) / (b))
#define max(a, b) ((a) > (b) ? (a) : (b))
#define FREQ_QOS_MAX_DEFAULT_VALUE INT_MAX
static unsigned int ceiling[8], freq[8], glk_min[3], glk_max[3], flw, flw_freq, glk_off, frame_load, frame_break, walt_limit;
'''
        code += functions('migt.c', 'static unsigned int frame_floor(', 'static bool top_app(')
        code += functions('millet.c', 'static void packet_command(', 'static void millet_signal(')
        code += functions('migt.c', 'static int parse_freq(', 'static ssize_t migt_freq_store(')
        code += functions('thermal.c', 'static ssize_t cpu_limits_store(', 'static DEVICE_ATTR_RW(cpu_limits)')
        code += r'''
#define cap(s) cpu_limits_store(NULL, NULL, s, sizeof(s) - 1)
#define game(s) parse_freq((char[]){s}, values)
int main(void)
{
    unsigned int values[8] = {};
    assert(frame_cap(3, true) == INT_MAX);
    ceiling[3] = 1900;
    assert(frame_cap(3, true) == 1900 && frame_cap(3, false) == INT_MAX);
    freq[3] = 2000;
    flw = flw_freq = 1;
    frame_load = 60;
    assert(frame_floor(3) == 1200);
    glk_min[1] = 1500;
    glk_max[1] = 1800;
    assert(frame_floor(3) == 1500);
    frame_load = 100;
    assert(frame_floor(3) == 1800);
    walt_limit = 1;
    assert(frame_cap(3, true) == 1800);
    frame_break = 1;
    assert(frame_floor(3) == 2000 && frame_cap(3, true) == 1900);
    frame_break = 0;
    glk_off = 1;
    assert(frame_floor(3) == 2000);
    assert(reclaim_pages_once(NULL, 0) == -ERANGE);
    assert(!reclaim_pages_once(NULL, 4096) && requested == 4096);
    assert(!reclaim_pages_once(NULL, 262144) && requested == 65536);
    assert(!reclaim_pages_once(NULL, 393216) && requested == 65536);
    assert(last_reclaimed == 23);
    reclaim_lock = 1;
    assert(reclaim_pages_once(NULL, 4096) == -EBUSY);
    assert(cap("cpu3 1800000\n") > 0 && caps[3] == 1800000);
    assert(cap("cpu3 0") < 0 && cap("cpu3 -1") < 0 && cap("cpu3 12bad") < 0);
    assert(cap("cpu3 9\0x") < 0 && caps[3] == 1800000);
    assert(cap("cpu8 1") < 0 && cap("cpu4294967296 1") < 0);
    caps[7] = -1;
    assert(cap("cpu7 500000") == -ENODEV);
    assert(!game("0:100 3:200 7:300\n") && values[3] == 200 && values[7] == 300);
    assert(!game("0") && !values[3] && !values[7]);
    assert(game("8:5") < 0 && game("3:500:1") < 0 && game("-1") < 0);
    packet_command(31, 1, 10010);
    packet_command(33, 1, 1000);
    assert(!millet_watching_tcp());
    for (int i = 0; i < 130; i++) packet_command(33, 1, 10000 + i);
    assert(packet_count == 128);
    packet_command(33, 2, 10011);
    packet_command(33, 1, 10010);
    assert(packet_count == 127);
    millet_tcp_input(10011);
    millet_tcp_input(10010);
    millet_tcp_input(10010);
    assert(packet_sent == 1 && packet_count == 126);
    packet_command(33, 3, 0);
    assert(!millet_watching_tcp());
}
'''
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / 'services'
            subprocess.run(['cc', '-std=gnu11', '-Wall', '-Werror', '-O2', '-x', 'c',
                            '-', '-o', binary], input=code, text=True, check=True)
            subprocess.run([binary], check=True)
