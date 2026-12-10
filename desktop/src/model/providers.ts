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
export const deviceProviders = ["deepseek", "codex", "claude", "antigravity", "newapi", "sub2api", "kimi-code", "kimi-api", "glm-coding-plan", "openai-usage"] as const;
export function isBalanceProvider(provider: Provider): boolean {
  return ["deepseek", "newapi", "sub2api", "kimi-api"].includes(provider);
}
export function hasSubscriptionWindows(provider: Provider): boolean {
  return provider === "kimi-code" || provider === "glm-coding-plan";
}
export function supportsDevice(provider: string): boolean {
  return (deviceProviders as readonly string[]).includes(provider);
}
