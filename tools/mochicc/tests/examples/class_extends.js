class Hewan { constructor(nama){ this.nama=nama; } suara(){ return "..."; } }
class Kucing extends Hewan { suara(){ return "meong"; } static jenis(){ return "mamalia"; } }
const k = new Kucing("Berry");
console.log(k.nama);
console.log(k.suara());
console.log(Kucing.jenis());
