struct AIChatTabState;

AIChatProvider* GetCustomAIProvider();
bool AIChatStartAPI(MainWindow* win, Str input, Str model);
struct AIChatAPIRequest;
AIChatAPIRequest* AIChatNewAPIRequestSync(Str message, Str& error);
bool AIChatRunAPIRequestSync(AIChatAPIRequest* request, Str& text, Str& error);
void AIChatReleaseAPIRequest(AIChatAPIRequest* request);
bool AIChatRunAPISync(Str message, Str& text, Str& error);
void AIChatCancelAPI(AIChatTabState* state);
void AIChatFinishAPI(AIChatTabState* state);
void AIChatResetAPI(AIChatTabState* state);
