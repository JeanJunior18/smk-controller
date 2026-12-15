// Pedido de café do rodapé: clicar copia a chave Pix. Se o navegador não deixar, seleciona o texto.
const key = document.getElementById('pix'), msg = document.getElementById('pix-msg'), ask = msg.textContent;
let timer;
document.getElementById('pix-copy').onclick = async () => {
  try {
    await navigator.clipboard.writeText(key.textContent);
    msg.textContent = 'Chave copiada, obrigado!';
  } catch {
    getSelection().selectAllChildren(key);
    msg.textContent = 'Copie com Ctrl+C:';
  }
  clearTimeout(timer);
  timer = setTimeout(() => { msg.textContent = ask; }, 4000);
};
