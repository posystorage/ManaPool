export const providers = [
  "deepseek",
  "codex",
  "claude",
  "antigravity",
  "newapi",
  "sub2api",
  "copilot", "kiro", "grok", "codebuddy", "codebuddy-cn", "workbuddy", "zcode",
  "trae", "trae-solo", "trae-cn", "trae-solo-cn",
  "kimi-code", "kimi-api", "glm-coding-plan", "openai-usage",
] as const;
export type Provider = (typeof providers)[number];
const legacyProviders: readonly Provider[] = ["deepseek", "codex", "claude", "antigravity", "newapi", "sub2api", "kimi-code", "kimi-api", "glm-coding-plan", "openai-usage"] as const;
export const deviceProviders = providers;
export type Delivery = "snapshot" | "access" | "direct";

export function extendedProvider(provider: Provider) {
  return !legacyProviders.includes(provider);
}

export function canRenew(provider: string) {
  return ["codex", "claude", "antigravity", "kiro", "grok", "codebuddy", "codebuddy-cn", "workbuddy"].includes(provider);
}

export function accessOnlyProvider(provider: string) {
  return ["zcode", "copilot", "trae", "trae-solo", "trae-cn", "trae-solo-cn"].includes(provider);
}

export function defaultDeployment(provider: Provider) {
  return !extendedProvider(provider) && provider !== "openai-usage";
}

export function deliveryFor(provider: Provider, mode?: Delivery): Delivery {
  if (mode === "snapshot") return mode;
  if (mode === undefined && provider === "copilot") return "snapshot";
  if (accessOnlyProvider(provider) || (mode === "access" && canRenew(provider))) return "access";
  return "direct";
}

export function isBalanceProvider(provider: Provider): boolean {
  return ["deepseek", "newapi", "sub2api", "kimi-api"].includes(provider);
}
export function hasSubscriptionWindows(provider: Provider): boolean {
  return provider === "kimi-code" || provider === "glm-coding-plan";
}
export function supportsDevice(provider: string): boolean {
  return (deviceProviders as readonly string[]).includes(provider);
}
