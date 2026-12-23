import './session.css';
export function element<T extends HTMLElement = HTMLElement>(id: string) {
  return document.getElementById(id) as T;
}

export class ApiError extends Error {
  constructor(readonly status: number, message: string, readonly code?: string) { super(message); }
}

export class BrowserSession {
  id = '';
  account = '';
  private opening?: Promise<void>;
  private token = sessionStorage.getItem('vsim.account') || '';

  node = '';
  nodes:string[] = [];
  constructor(private readonly target = new URLSearchParams(location.search).get('node') || '',
              private readonly peer = false,
              private readonly instrument?:{run_id:string;generation_id:string;platform_id:number;equipment_id:number}) {
    window.addEventListener('pageshow', event => {
      if (event.persisted && this.account && sessionStorage.getItem('vsim.account') !== this.token) location.reload();
    });
    window.addEventListener('pagehide', event => {
      if (event.persisted) return;
      if (this.id) {
        void fetch('/api/v1/sessions/' + this.id, {
          method: 'DELETE', headers: {'X-Client-Id': this.id}, keepalive: true
        }).catch(() => {});
        this.id = '';
      }
    });
  }

  call = async <T>(path: string, method = 'GET', body?: object, lease?: string, throughTick?: string): Promise<T> => {
    const headers = new Headers();
    if (path === '/sessions' && method === 'POST' && this.token)
      headers.set('Authorization', 'Bearer ' + this.token);
    if (path === '/sessions' && this.target) headers.set('X-World-Node', this.target);
    if (this.id) headers.set('X-Client-Id', this.id);
    if (lease) headers.set('X-Lease-Id', lease);
    if (throughTick) headers.set('X-Through-Tick', throughTick);
    if (body) headers.set('Content-Type', 'application/json');
    if (method === 'POST') headers.set('Idempotency-Key', crypto.randomUUID());
    const res = await fetch('/api/v1' + path, {method, headers, redirect: 'error',
      body: body ? JSON.stringify(body) : undefined, signal: AbortSignal.timeout(4500)});
    const result = res.status === 204 ? undefined : await res.json();
    if (!res.ok) throw new ApiError(res.status, result?.message || '服务请求失败', result?.code);
    return result;
  };

  open() {
    return this.opening ??= this.connect().finally(() => { this.opening = undefined; });
  }

  private async connect() {
    for (;;) {
      try {
        const session = await this.call<{client_id: string; account?: string; node?:string; lobby_nodes?:string[]}>('/sessions', 'POST', {client_kind:'browser',instrument:this.instrument});
        if(this.target && session.node!==this.target)throw Error('目标世界节点不匹配');
        if(this.id==='' && this.node && (this.node!==session.node || this.account!==(session.account||''))){
          location.reload();
          throw Error('正在重新同步账号和节点');
        }
        this.node=session.node||'local';
        this.nodes=session.lobby_nodes||[this.node];
        this.id = session.client_id;
        this.account = session.account || '';
        if (this.account) sessionStorage.setItem('vsim.account', this.token);
        return;
      } catch (error) {
        if (this.peer || !(error instanceof ApiError) || error.code !== 'account_required') throw error;
        sessionStorage.removeItem('vsim.account');
        const dialog = document.createElement('dialog');
        dialog.className = 'account-login';
        dialog.innerHTML = `<form method="dialog">
          <strong>连接仿真服务</strong><label for="account-key"></label>
          <input type="password" autocomplete="off" required maxlength="249" id="account-key">
          <button>进入我的工作区</button></form>`;
        dialog.querySelector('label')!.textContent = this.token ? '令牌无效，请重新输入' : '请输入个人访问令牌';
        document.body.appendChild(dialog);
        dialog.oncancel = event => event.preventDefault();
        dialog.showModal();
        await new Promise<void>(resolve => { dialog.onclose = () => resolve(); });
        this.token = dialog.querySelector('input')!.value.trim();
        dialog.remove();
      }
    }
  }

}

export function installPanelToggle() {
  const toggle = element('toggle-panels');
  toggle.addEventListener('click', () => {
    const hidden = document.body.classList.toggle('panels-hidden');
    toggle.setAttribute('aria-pressed', String(hidden));
    toggle.textContent = hidden ? '显示面板' : '隐藏面板';
  });
}
