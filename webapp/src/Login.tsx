import { createSignal } from "solid-js";
import { setAuth, loginError, setLoginError } from "./state";

// The camera's owner token (the vendor app's OwnerToken, 32 characters; see the integration's README for how to
// get it). Kept only in this browser: sessionStorage, or localStorage with "Remember me".
export default function Login() {
  const [token, setToken] = createSignal("");
  const [remember, setRemember] = createSignal(false);
  const submit = (e: SubmitEvent) => {
    e.preventDefault();
    setLoginError("");
    setAuth({ t: token().trim() }, remember()); // the connection effect logs in, or puts the error here
    setToken("");
  };
  return (
    <div class="login">
      <form class="card" onSubmit={submit}>
        <h1>CareCam</h1>
        <input autocomplete="username" value="owner" hidden readOnly />
        <label>Owner token<input name="token" type="password" value={token()} onInput={(e) => setToken(e.currentTarget.value)} autocomplete="current-password" required minLength={16} /></label>
        <label class="row"><input type="checkbox" checked={remember()} onChange={(e) => setRemember(e.currentTarget.checked)} />Remember me on this browser</label>
        <button>Sign in</button>
        <p class="err">{loginError()}</p>
      </form>
    </div>
  );
}
